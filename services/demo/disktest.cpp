// z-demo — 磁碟的測試（scripts/test-disk.py 用 send z-demo … 叫）：不經過圖，一次做一點，中間讓測試去弄壞別的東西
//   file.check   一直讀 /boot/test.bin，每讀完一次印出 CRC；file.stop 停
//   disk.write   用現在的「第幾次準備好」一直寫同一個 sector，直到被拒絕
//   disk.stale   再用那個舊的次數寫一次：一定要被拒絕
#include "../../libs/fat/fat.h"
#include <zeton/service.h>
using namespace zeton;
namespace {
enum class Job : uint8_t { None, Open, Read, Write } g_job;
uint32_t g_file, g_crc, g_passes, g_times, g_writes;
uint64_t g_at, g_size, g_sector;
void say(const char* a, uint64_t n, const char* b = "", uint32_t hex = 0) {
    char line[100];
    uint32_t k = 0;
    auto put = [&](const char* s) { while (*s && k < 98) line[k++] = *s++; };
    char t[21];
    int i = 20;
    t[i] = 0;
    do t[--i] = char('0' + n % 10); while (n /= 10);
    put(a); put(t + i); put(b);
    if (hex || *b) for (int d = 8; d--;) line[k++] = "0123456789abcdef"[hex >> (4 * d) & 15];
    line[k] = 0;
    zt::log(line);
}
void step() {
    if (g_job == Job::Open) {
        rpc::fsd::open_request q;
        rpc::fsd::open_reply a;
        for (int i = 0; "/boot/test.bin"[i]; ++i) q.path[i] = "/boot/test.bin"[i];
        const auto c = zt::call<rpc::fsd::open>("z-fsd", q, a);
        if (c != zt::Called::Ok || a.result) { say("file.check cannot open: ", uint64_t(c) * 100 + a.result); g_job = Job::None; return; }
        g_file = a.file; g_size = a.size; g_at = 0; g_crc = 0;
        g_job = Job::Read;
    } else if (g_job == Job::Read) {
        rpc::fsd::read_reply a;
        const auto c = zt::call<rpc::fsd::read>("z-fsd", {.file = g_file, .count = svc::kCallData, .offset = g_at}, a);
        if (c != zt::Called::Ok || a.result) { say("file.check cannot read: ", uint64_t(c) * 100 + a.result); g_job = Job::None; return; }
        g_crc = fat::crc32(zt::call_data("z-fsd"), a.count, g_crc);
        g_at += a.count;
        if (a.count && g_at < g_size) return;
        say("file.check pass ", ++g_passes, " crc=", g_crc);
        g_at = 0; g_crc = 0; // 同一個開著的檔案，從頭再讀
    } else if (g_job == Job::Write) {
        rpc::blkd::transfer_reply a;
        for (int i = 0; i < 512; ++i) zt::call_data("z-blkd")[i] = uint8_t(0xA5 ^ i);
        const auto c = zt::call<rpc::blkd::write>("z-blkd", {.times = g_times, .count = 1, .sector = g_sector}, a);
        if (c == zt::Called::Ok && !a.result) { ++g_writes; return; }
        say("disk.write refused after ", g_writes, " code=", uint32_t(c) << 8 | a.result);
        g_job = Job::None;
    }
}
} // namespace
bool disk_test(const char* ev, const svc::Body&) {
    if (zt::same(ev, "file.check")) { g_job = Job::Open; g_passes = 0; }
    else if (zt::same(ev, "file.stop")) g_job = Job::None;
    else if (zt::same(ev, "disk.write")) {
        g_writes = 0;
        for (uint32_t gen = 1; gen < 40; ++gen) for (uint32_t n = 1; n < 30; ++n) { // 正常要從 disk.ready 知道；測試直接試
            rpc::blkd::info_reply a;
            if (zt::call<rpc::blkd::info>("z-blkd", {.times = gen << 12 | n}, a) != zt::Called::Ok || a.result) continue;
            g_times = gen << 12 | n;
            g_sector = a.sectors - 40;                     // 備份的分區表前面：沒有人用
            g_job = Job::Write;
        }
    } else if (zt::same(ev, "disk.stale")) { g_writes = 0; g_job = Job::Write; }
    else return false;
    zt::poll(step, 2);
    return true;
}
