// z-blkd — class blkd：z-blkd.scxml，virtio 磁碟（階段二 §8.6）
//
// 讀寫用 Call 進來（zeton/rpc/blkd.proto），不經過圖。每個客戶同時最多一個請求，所以第幾個客戶就用第幾格。
// 每次準備好，times 就變；請求帶的不一樣就回 Aborted，重設以前送的寫入不會在重設以後才寫進去。
#include "../../libs/virtio/virtio.h"
#include <zeton/service.h>
#include <zeton/sys.h>

ZT_CHART("z-blkd.scxml")

using namespace zeton;
namespace api = rpc::blkd;

namespace {
constexpr uint32_t kQueueRoom = 64 << 10, kHeads = 64 << 10, kData = 128 << 10, kDataEach = 64 << 10; // DMA 記憶體怎麼分
constexpr uint32_t kSector = 512, kMaxCount = svc::kCallData / kSector;
constexpr uint32_t kIn = 0, kOut = 1, kFlush = 4, kGetId = 8;                 // virtio-blk 的請求
constexpr uint64_t kSizeMax = 1 << 1, kReadOnly = 1 << 5, kCanFlush = 1 << 9; // 功能
struct Head { uint32_t type, _pad; uint64_t sector; volatile uint8_t status; uint8_t _p[7]; char id[24]; };
static_assert(sizeof(Head) == 48);
} // namespace

class blkd {
    virtio::Device device;
    virtio::Queue queue;
    uint64_t features = 0, sectors = 0;
    uint32_t most = 0;                      // 一次最多幾個 sector
    uint32_t round = 0;                     // 這一次啟動以後，第幾次準備好
    char serial[21] = {};
    enum class Phase : uint8_t { Off, Ready, None } phase = Phase::Off; // None：沒有磁碟，或放棄了
    struct Pending { bool used, sent; uint32_t type, count; uint64_t since; } pending[svc::kMaxClients] = {}; // sent：在裝置手上
    uint64_t resets[3] = {};

    static blkd& self() { return zt::self<blkd>(); }
    uint32_t times() const { return zt::generation() << 12 | (round & 0xFFF); } // 重啟過也不會和以前的一樣
    static uint64_t ms(uint64_t n) { return zt::clock_hz() / 1000 * n; }
    static Head& head(uint32_t i) { return *virtio::Device::memory<Head>(kHeads + i * 64); }

    void submit(uint32_t i, uint32_t type, uint64_t sector, uint32_t bytes) {
        Head& h = head(i);
        h.type = type;
        h._pad = 0;
        h.sector = sector;
        h.status = 0xFF;
        const uint16_t d = uint16_t(i * 3);
        const uint64_t at = device.phys(kHeads + i * 64);
        queue.desc(d) = {at, 16, virtio::kNext, uint16_t(d + 1)};
        if (bytes) queue.desc(uint16_t(d + 1)) = {type == kGetId ? at + 24 : device.phys(kData + i * kDataEach), bytes, uint16_t(virtio::kNext | (type == kOut ? 0 : virtio::kWrite)), uint16_t(d + 2)};
        else queue.desc(d).next = uint16_t(d + 2);
        queue.desc(uint16_t(d + 2)) = {at + 16, 1, virtio::kWrite, 0};
        queue.push(d);
        queue.kick();
    }
    void finish(uint32_t i, uint8_t result) {
        Pending& p = pending[i];
        if (!p.used) return;
        p.used = false;
        if (p.type == kIn && result == api::RESULT_UNSPECIFIED) {
            const auto* from = virtio::Device::memory<const uint64_t>(kData + i * kDataEach);
            auto* to = reinterpret_cast<uint64_t*>(zt::client_data(int(i)));
            for (uint32_t k = 0; k < p.count * kSector / 8; ++k) to[k] = from[k];
        }
        zt::answer<api::read>(int(i), {.result = result}); // read、write、flush 的回覆是同一種
    }
    void drain() {
        uint16_t d;
        uint32_t len;
        while (queue.pop(d, len)) {
            const uint32_t i = d / 3;
            if (d % 3 || i >= svc::kMaxClients || !pending[i].sent) { zt::post("device.error"); return; } // 我們沒有送過這個
            pending[i].sent = false;
            const uint8_t s = head(i).status;
            finish(i, s == 0 ? api::RESULT_UNSPECIFIED : api::RESULT_FAILED);
        }
        if (!queue.sane()) zt::post("device.error");
    }
    void look() {
        if (phase != Phase::Ready) return;
        const auto irq = device.info().irq;
        drain();
        if (irq == svc::IrqKind::Line) device.interrupt();
        if (irq != svc::IrqKind::Poll) sys::call(svc::kSlotIrq, abi::Method::IrqAck);
        drain(); // 遮著的時候做完的，不會再通知一次
        bool busy = false;
        for (const Pending& p : pending) {
            busy |= p.sent;
            if (p.sent && sys::now() - p.since > ms(5000)) { zt::log("the disk does not answer"); return zt::post("device.error"); }
        }
        if (device.broken()) { zt::log("the disk reports an error"); return zt::post("device.error"); }
        pace(busy);
    }
    void pace(bool busy) { zt::poll([] { self().look(); }, busy && device.info().irq == svc::IrqKind::Poll ? 10 : 1000); }

    void take(int client, uint32_t type, const api::transfer_request& q) {
        const uint32_t i = uint32_t(client);
        uint8_t no = api::RESULT_UNSPECIFIED;
        if (phase == Phase::None) no = api::RESULT_ABSENT;
        else if (phase != Phase::Ready || q.times != times() || pending[i].sent) no = api::RESULT_ABORTED; // sent：上一代的客戶送的，裝置還沒做完
        else if (type != kFlush && (!q.count || q.count > most || q.sector > sectors || q.count > sectors - q.sector)) no = api::RESULT_RANGE;
        else if (type == kOut && features & kReadOnly) no = api::RESULT_FAILED;
        if (no || (type == kFlush && !(features & kCanFlush))) return zt::answer<api::read>(client, {.result = no}); // 沒有快取就不用排空
        if (type == kOut) {
            const auto* from = reinterpret_cast<const uint64_t*>(zt::client_data(client));
            auto* to = virtio::Device::memory<uint64_t>(kData + i * kDataEach);
            for (uint32_t k = 0; k < q.count * kSector / 8; ++k) to[k] = from[k];
        }
        pending[i] = {true, true, type, q.count, sys::now()};
        submit(i, type, type == kFlush ? 0 : q.sector, type == kFlush ? 0 : q.count * kSector);
        pace(true);
    }
    void abort_all(uint8_t result) { for (uint32_t i = 0; i < svc::kMaxClients; ++i) { finish(i, result); pending[i].sent = false; } }

  public:
    void fill(msg::disk::ready& m) { m = {.disk = 1, .times = times()}; }
    void fill(msg::disk::lost& m) { m = {.disk = 1, .times = times()}; }
    void fill(msg::disk::none& m) { m.disk = 1; }

    ZT_ENTER(blkd, probing) {
        phase = Phase::Off;
        if (!device.open()) return zt::post("error.absent");
        if (!device.reset(ms(100)) || !device.negotiate(kSizeMax | kReadOnly | kCanFlush, features)) return zt::post("error.device");
        sectors = device.config64(0);
        const uint32_t segment = features & kSizeMax ? device.config32(8) : 0;
        most = segment && segment / kSector < kMaxCount ? segment / kSector : kMaxCount;
        zt::post(sectors && most ? "done" : "error.device");
    }
    ZT_ENTER(blkd, queueing) {
        if (!queue.setup(device, 0, 0, kQueueRoom, 64) || queue.size() < 3 * svc::kMaxClients || !device.ready()) return zt::post("error.device");
        for (Pending& p : pending) p = {};
        // 問序號：核對是不是同一顆磁碟用。順便確認佇列會動
        for (char& c : head(0).id) c = 0;
        submit(0, kGetId, 0, 20);
        uint16_t d;
        uint32_t len;
        for (const uint64_t t0 = sys::now(); !queue.pop(d, len);) {
            if (!queue.sane() || sys::now() - t0 > ms(5000)) return zt::post("error.device");
            sys::yield();
        }
        const bool good = head(0).status == 0;
        for (int i = 0; i < 20; ++i) serial[i] = good && head(0).id[i] >= ' ' && head(0).id[i] < 127 ? head(0).id[i] : 0;
        zt::post("done");
    }
    ZT_ENTER(blkd, ready) {
        ++round;
        phase = Phase::Ready;
        pace(false);
        look(); // 重設以前的中斷可能還遮著
    }
    ZT_ENTER(blkd, resetting) {
        phase = Phase::Off;
        abort_all(api::RESULT_ABORTED);
        const uint64_t t = sys::now();
        const bool often = resets[0] && t - resets[0] < ms(30000); // 這次以外，30 秒內已經有 3 次
        resets[0] = resets[1]; resets[1] = resets[2]; resets[2] = t;
        if (often) return zt::post("limit");
        zt::post(device.reset(ms(100)) ? "done" : "error.device");
    }
    ZT_ENTER(blkd, broken) { phase = Phase::None; abort_all(api::RESULT_ABSENT); zt::log("the disk is given up"); }
    ZT_ENTER(blkd, absent) { phase = Phase::None; }

    void start() {
        zt::serve<api::info>([](int client, const api::info_request& q) {
            blkd& b = self();
            api::info_reply a;
            a.result = b.phase == Phase::None ? api::RESULT_ABSENT : b.phase != Phase::Ready || q.times != b.times() ? api::RESULT_ABORTED : api::RESULT_UNSPECIFIED;
            if (!a.result) {
                a.read_only = b.features & kReadOnly;
                a.sectors = b.sectors;
                for (int i = 0; i < 20; ++i) a.serial[i] = b.serial[i];
            }
            zt::answer<api::info>(client, a);
        });
        zt::serve<api::read>([](int client, const api::transfer_request& q) { self().take(client, kIn, q); });
        zt::serve<api::write>([](int client, const api::transfer_request& q) { self().take(client, kOut, q); });
        zt::serve<api::flush>([](int client, const api::flush_request& q) { self().take(client, kFlush, {.times = q.times}); });
        zt::on_client_gone([](int client) { self().pending[client].used = false; }); // 裝置可能還在做：sent 留著，做完才能再用那一格
    }
};

int main() {
    zt::self<blkd>().start();
    return zt::run<blkd>();
}
