// Zeton — 核心日誌（說明見 zeton/klog.h）
#include <stddef.h>
#include <zeton/arch.h>
#include <zeton/framebuffer.h>
#include <zeton/klog.h>
#include <zeton/abi.h>
#include <zeton/mm.h>

namespace zeton::klog {

namespace {
// 最近的日誌留一份在這裡：螢幕晚一點才能用，停機時也要補印；z-debugd 也從這裡讀（zeton/abi.h 的 KlogCtl）
constexpr uint32_t kRing = (abi::kKlogPages - 1) * 4096, kRecent = 8192; // kRecent：螢幕補印多少
struct alignas(4096) Shared {
    alignas(4096) abi::KlogCtl ctl;
    alignas(abi::HostMail::kOffset) abi::HostMail mail;
    alignas(4096) char text[kRing];
} g_shared;
abi::KlogCtl& g_ctl = g_shared.ctl;
uint32_t g_count = 0;   // 自己記一份：共用的那個別人寫得到，不能信
bool g_mine = false;    // 停機了，或 z-init 都不在了：不再等別人印
LogBox* g_box = nullptr;
uint64_t g_hz = 0;
bool g_screen = false, g_file_only = false;

void emit(const char* s, uint32_t n) {
    if (g_file_only) return logbox_write(g_box, s, n);
    bool on = arch::irq_save(); // idle 印到一半會被 init 打斷，下面這些要一次做完
    for (uint32_t i = 0; i < n; ++i) g_shared.text[g_count++ % kRing] = s[i];
    g_ctl.count = g_count;
    if (g_box) logbox_write(g_box, s, n);
    if (g_screen)
        for (uint32_t i = 0; i < n; ++i) fb::text_putc(s[i]);
    arch::irq_restore(on);
    flush();
}

void wait_seconds(uint64_t s) {
    if (!g_hz) { for (uint64_t i = 0; i < s * 200000000; ++i) arch::cpu_relax(); return; }
    for (uint64_t t0 = arch::now(); arch::now() - t0 < s * g_hz;) arch::cpu_relax();
}
} // namespace

// 還沒印的印到序列埠。序列埠慢，所以一次一個字、中間開中斷
void flush() {
    for (;;) {
        const bool on = arch::irq_save();
        uint32_t at = g_ctl.printed, left = g_count - at;
        if (left > kRing) { left = kRing; at = g_count - kRing; }
        const uint32_t taken = g_ctl.taken;
        const bool mine = g_mine || !taken || (taken == 1 && left > kRing / 2);
        if (left && mine && g_ctl.drawn) { // z-debugd 不在了，它畫的那一行還在
            g_ctl.drawn = 0;
            for (const char* c = "\r\x1b[K"; *c; ++c) arch::early_console_putc(*c);
        }
        if (left && mine) {
            g_ctl.printed = at + 1;
            arch::early_console_putc(g_shared.text[at % kRing]);
        }
        arch::irq_restore(on);
        if (!left || !mine) return;
    }
}
void reclaim() {
    g_mine = true;
    g_ctl.taken = 0;
    flush();
}
uint64_t share() {
    static_assert(offsetof(Shared, mail) == abi::HostMail::kOffset && offsetof(Shared, text) == 4096);
    g_ctl.magic = abi::kKlogMagic;
    g_ctl.size = kRing;
    return mm::v2p(&g_shared);
}

void puts(const char* s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    emit(s, n);
}
void putc(char c) { emit(&c, 1); }

void hex(uint64_t v) {
    char b[18] = {'0', 'x'};
    for (int i = 0; i < 16; ++i) b[2 + i] = "0123456789ABCDEF"[v >> (60 - 4 * i) & 0xF];
    emit(b, 18);
}

void dec(uint64_t v) {
    char buf[21];
    int i = 20;
    buf[i] = 0;
    do { buf[--i] = char('0' + v % 10); v /= 10; } while (v && i > 0);
    puts(&buf[i]);
}

Whole::Whole() : on(arch::irq_save()) {}
Whole::~Whole() { arch::irq_restore(on); }

void line(const char* tag, const char* msg) {
    Whole w;
    puts("[");
    puts(tag);
    puts("] ");
    puts(msg);
    puts("\n");
}

void reg(int i, const char* name, uint64_t v) {
    if (i && i % 3 == 0) puts("\n");
    int n = 0;
    while (name[n]) ++n;
    for (; n < 5; ++n) puts(" ");
    puts(name);
    puts("=");
    hex(v);
}

void attach(LogBox* box, uint64_t clock_hz) {
    if (!g_box) logbox_state(box, LogState::Kernel);
    g_box = box;
    g_hz = clock_hz;
}
bool collecting() { return g_box; }
void file_only(bool on) { g_file_only = on && g_box; }

void to_screen() {
    if (g_screen || !fb::text_start()) return;
    for (uint32_t i = g_count > kRecent ? g_count - kRecent : 0; i < g_count; ++i) fb::text_putc(g_shared.text[i % kRing]);
    g_screen = true;
}

[[noreturn]] void die() {
    arch::irq_disable();
    reclaim();
    to_screen();
    if (g_box) {
        puts("[log] restarting in 20 s to save this log\n");
        logbox_state(g_box, LogState::Crashed);
        wait_seconds(20);
        arch::reboot();
    }
    arch::halt_forever();
}

namespace {
constexpr uint64_t kPageSeconds = 15;
// 整份日誌一頁一頁顯示，給人拍照：有些機器（Mac）重開機後 RAM 的內容就不在了，loader 存不到檔案。
// 畫面夠寬就分兩欄。draw = false 只算有幾頁
uint32_t show_pages(bool draw, uint32_t total) {
    uint32_t cols, rows;
    if (!fb::text_size(cols, rows) || rows < 4) return 0;
    const uint32_t split = cols >= 140 ? 2 : 1, w = (cols - (split - 1) * 3) / split, h = rows - 1;
    const uint64_t end = g_box->written, begin = end > kLogBoxText ? end - kLogBoxText : 0;
    uint32_t page = 0, x = 0, y = 0;
    auto clear = [&] { for (uint32_t r = 0; r < rows; ++r) for (uint32_t c = 0; c < cols; ++c) fb::text_at(c, r, ' '); };
    auto done = [&] {
        ++page;
        if (!draw) return;
        char foot[] = "--- log page 00 of 00, take a photo ---";
        foot[13] = char('0' + page / 10 % 10); foot[14] = char('0' + page % 10);
        foot[19] = char('0' + total / 10 % 10); foot[20] = char('0' + total % 10);
        for (uint32_t i = 0; foot[i]; ++i) fb::text_at(i, rows - 1, foot[i]);
        wait_seconds(kPageSeconds);
    };
    if (draw) clear();
    for (uint64_t i = begin; i < end; ++i) {
        const char c = g_box->text[i % kLogBoxText];
        if (c == '\r') continue;
        if (c == '\n' || x == w) { x = 0; ++y; }
        if (y == h * split) { // 還有字才換頁
            done();
            if (draw) clear();
            y = 0;
        }
        if (c == '\n') continue;
        if (draw) fb::text_at(y / h * (w + 3) + x, y % h, c);
        ++x;
    }
    if (x || y) done();
    return page;
}
} // namespace

void finish() {
    arch::irq_disable();
    if (!g_box) { // 平常的重開機：把還沒印的印完就好
        reclaim();
        return arch::reboot();
    }
    puts("[log] boot finished, showing the whole log page by page, then restarting to save it\n");
    logbox_state(g_box, LogState::Idle);
    reclaim();
    show_pages(true, show_pages(false, 0));
    arch::reboot();
    puts("[log] this machine cannot restart by itself: press the reset button\n");
}

} // namespace zeton::klog
