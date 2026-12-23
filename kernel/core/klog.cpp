// Zeton — 核心日誌（說明見 zeton/klog.h）
#include <zeton/arch.h>
#include <zeton/framebuffer.h>
#include <zeton/klog.h>

namespace zeton::klog {

namespace {
// 最近的日誌留一份在這裡：螢幕晚一點才能用，停機時也要補印
constexpr uint32_t kRecent = 8192;
char g_recent[kRecent];
uint32_t g_count = 0;
LogBox* g_box = nullptr;
uint64_t g_hz = 0;
bool g_screen = false, g_file_only = false;

void emit(const char* s, uint32_t n) {
    if (g_file_only) return logbox_write(g_box, s, n);
    for (uint32_t i = 0; i < n; ++i) arch::early_console_putc(s[i]); // 慢，所以不關中斷
    bool on = arch::irq_save(); // kmod 印到一半會被 init 打斷，下面這些要一次做完
    for (uint32_t i = 0; i < n; ++i) g_recent[g_count++ % kRecent] = s[i];
    if (g_box) logbox_write(g_box, s, n);
    if (g_screen)
        for (uint32_t i = 0; i < n; ++i) fb::text_putc(s[i]);
    arch::irq_restore(on);
}

void wait_seconds(uint64_t s) {
    if (!g_hz) { for (uint64_t i = 0; i < s * 200000000; ++i) arch::cpu_relax(); return; }
    for (uint64_t t0 = arch::now(); arch::now() - t0 < s * g_hz;) arch::cpu_relax();
}
} // namespace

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
    for (uint32_t i = g_count > kRecent ? g_count - kRecent : 0; i < g_count; ++i) fb::text_putc(g_recent[i % kRecent]);
    g_screen = true;
}

[[noreturn]] void die() {
    arch::irq_disable();
    to_screen();
    if (g_box) {
        puts("[log] restarting in 20 s to save this log\n");
        logbox_state(g_box, LogState::Crashed);
        wait_seconds(20);
        arch::reboot();
    }
    arch::halt_forever();
}

void finish() {
    puts("[log] boot finished, restarting to save this log\n");
    logbox_state(g_box, LogState::Idle);
    arch::reboot();
    puts("[log] this machine cannot restart by itself: press the reset button\n");
}

} // namespace zeton::klog
