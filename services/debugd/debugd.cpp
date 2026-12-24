// z-debugd — 序列埠和遙測（設計：階段二 §5）
//
//   print_log   核心日誌環 → 序列埠
//   read_keys   序列埠 → 按鍵
//   forward     各服務的飛行紀錄 → trace 裝置（模擬器的 SCXML 面板）
// 它死了系統照常：核心接手印日誌，z-init 收回中斷線、重啟它。
#include <zeton/boot_info.h>
#include <zeton/service.h>
#include <zeton/service_abi.h>
#include <zeton/sys.h>
#include <zeton/trace.h>

ZT_CHART("z-debugd.scxml")

using namespace zeton;

namespace {
const svc::DebugDir& g_dir = *reinterpret_cast<const svc::DebugDir*>(svc::kDebugDirVa);
abi::KlogCtl& g_log = *reinterpret_cast<abi::KlogCtl*>(svc::kKlogVa);
const volatile char* const g_text = reinterpret_cast<const volatile char*>(svc::kKlogVa + 4096);
volatile uint8_t* const g_trace = reinterpret_cast<volatile uint8_t*>(svc::kTraceVa);
constexpr uint8_t kFirstChart = 64; // 圖編號 = 這個 + 服務編號；前面的是核心裡的模組
} // namespace

class debugd {
    bool console = false; // 序列埠歸我

    // ---- 序列埠：核心已經設定好鮑率、中斷 ----
    void tx(char c) {
        if (c == '\n') tx('\r');
        switch (ConsoleKind(g_dir.console_kind)) {
        case ConsoleKind::Pc16550:
            for (sys::Msg m; sys::invoke(&m, svc::kSlotConsole, abi::Method::PortIn, g_dir.console_base + 5, 1) == abi::Status::Ok && !(m.mr[0] & 0x20);) {}
            sys::call(svc::kSlotConsole, abi::Method::PortOut, g_dir.console_base, 1, uint8_t(c));
            break;
        case ConsoleKind::Mmio16550: {
            auto* r = reinterpret_cast<volatile uint8_t*>(svc::kConsoleVa + g_dir.console_base);
            while (!(r[5] & 0x20)) {}
            r[0] = uint8_t(c);
            break;
        }
        case ConsoleKind::Pl011: {
            auto* r = reinterpret_cast<volatile uint32_t*>(svc::kConsoleVa + g_dir.console_base);
            while (r[0x18 / 4] & 1u << 5) {}
            r[0] = uint8_t(c);
            break;
        }
        default: break;
        }
    }
    void print_log() {
        while (g_log.taken) {
            uint32_t at = g_log.printed;
            const uint32_t end = g_log.count;
            if (at == end) return;
            if (end - at > g_log.size) at = end - g_log.size; // 落後太多，核心已經補印過了
            const char c = g_text[at % g_log.size];
            g_log.printed = at + 1; // 先記再印：核心等不及時會從這裡接下去
            tx(c);
        }
        console = false;
        zt::post("console.lost");
    }
    void read_keys() {
        for (;;) { // 經核心讀：bdm 也要知道有人按鍵（P3 模組搬走後改成自己讀）
            sys::Msg m;
            sys::raw(abi::Op::DebugGetc, 0, m);
            if (int64_t(m.mr[0]) < 0) return;
            char line[] = "key 000";
            for (int i = 6, v = int(m.mr[0] & 0xFF); i >= 4; --i, v /= 10) line[i] = char('0' + v % 10);
            zt::log(line);
        }
    }

    // ---- trace 裝置：格式見 zeton/trace.h。核心也寫它，但插不進來：它的那一方是最低優先權 ----
    void put(uint64_t v, int bytes) { for (int i = 0; i < bytes; ++i) g_trace[trace::kDataReg] = uint8_t(v >> (8 * i)); }
    void puts(const char* s, uint32_t max) { for (uint32_t i = 0; i < max && s[i]; ++i) g_trace[trace::kDataReg] = uint8_t(s[i]); }
    void commit() { *reinterpret_cast<volatile uint32_t*>(g_trace + trace::kCommitReg) = 1; }

    struct { uint64_t at; bool known; } seen[16] = {};

    bool announce(uint32_t id, uint32_t from) { // 面板看到同一個編號再登記一次，就從頭來過
        const auto& e = g_dir.e[id];
        from = from == 1 && e.text[1] ? 1 : 0;
        seen[id].known = e.text[from];
        if (!seen[id].known) return false;
        put(uint8_t(trace::Type::Register), 1);
        put(kFirstChart + id, 1);
        put(e.text[from], 8);
        put(e.size[from], 4);
        puts(e.name, 32);
        commit();
        return true;
    }
    // 中間漏掉了（自己剛重啟，舊的已經被蓋掉；或它寫得太快）：從它的狀態頁知道現在在哪些 state，從那裡接下去
    void resync(uint32_t id, const svc::Flight& f) {
        const auto& s = *reinterpret_cast<const volatile svc::Status*>(svc::kAllStatusVa + id * 0x1000);
        seen[id].at = f.head;
        svc::fence();
        if (s.magic != svc::kStatusMagic || !announce(id, s.chart_from)) return;
        const uint64_t conf = s.configuration;
        for (uint32_t i = 0; i < 64; ++i) {
            if (!(conf >> i & 1)) continue;
            put(uint8_t(trace::Type::Enter), 1);
            put(kFirstChart + id, 1);
            put(i, 2);
            commit();
        }
    }
    void forward(uint32_t id) {
        const auto& f = *reinterpret_cast<const svc::Flight*>(svc::kAllFlightVa + id * 0x4000);
        constexpr uint32_t N = svc::Flight::kBytes;
        for (int n = 0; n < 256; ++n) { // 一次最多這麼多，別的服務和日誌才輪得到
            uint64_t& at = seen[id].at;
            const uint64_t head = f.head;
            if (at == head) return;
            if (head < at || head - at > N) return resync(id, f);
            svc::fence();
            struct { svc::FlightRec r; char name[64]; } e;
            auto copy = [&](uint8_t* d, uint64_t from, uint32_t len) { for (uint32_t i = 0; i < len; ++i) d[i] = static_cast<const volatile uint8_t*>(f.data)[(from + i) % N]; };
            copy(reinterpret_cast<uint8_t*>(&e.r), at, sizeof e.r);
            const uint64_t size = sizeof e.r + (e.r.len + 7u) / 8 * 8;
            const bool good = e.r.type >= svc::kFlightStart && e.r.type <= uint8_t(trace::Type::Exec) && e.r.len <= 56 && size <= head - at;
            if (good) copy(reinterpret_cast<uint8_t*>(e.name), at + sizeof e.r, e.r.len);
            svc::fence();
            if (!good || f.reserve - at > N) return resync(id, f); // 寫壞了，或讀到一半被蓋掉
            e.name[e.r.len] = 0;
            at += size;
            if (e.r.chart) continue; // 子圖還沒有送
            if (e.r.type == svc::kFlightStart) { announce(id, e.r.a); continue; }
            if (!seen[id].known) continue;
            const auto type = trace::Type(e.r.type);
            put(e.r.type, 1);
            put(kFirstChart + id, 1);
            if (type == trace::Type::Event) put(e.r.a, 1);
            else if (type != trace::Type::Error) put(e.r.a, 2);
            if (type == trace::Type::Transition) put(e.r.b, 2);
            if (type == trace::Type::Event || type == trace::Type::Transition || type == trace::Type::Error) puts(e.name, 56);
            commit();
        }
    }

  public:
    ZT_ENTER(debugd, attach) {
        console = g_dir.magic == svc::kDirMagic && g_dir.console_kind && g_log.magic == abi::kKlogMagic;
        if (console) g_log.taken = 1;
        if (g_dir.trace) commit(); // 上一次可能死在寫到一半
        zt::post(console ? "console.ok" : "console.none");
    }

    void work() {
        if (console) {
            read_keys();
            sys::call(svc::kSlotConsoleIrq, abi::Method::IrqAck);
            read_keys(); // 遮著的時候才到的字，上緣觸發的線不會再通知一次
            print_log();
        }
        if (g_dir.trace)
            for (uint32_t id = 0; id < g_dir.count && id < 16; ++id) forward(id);
    }
};

int main() {
    zt::poll([] { zt::self<debugd>().work(); }, 50); // 日誌和飛行紀錄都沒有人來叫：每 50 ms 看一次
    return zt::run<debugd>();
}
