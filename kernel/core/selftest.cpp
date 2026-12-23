// Zeton — 故意犯錯的測試動作
// 平常用不到：測試把開機檔的 kernel.scxml 換成多了 test_* state 的版本（emulator/tests/zeton-mm.test.mjs、
// os/scripts/test-qemu.sh），進入那個 state 就犯錯，確認真的會故障、而且報得出是哪個 state。
#include <zeton/arch.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/state_section.h>

extern "C" char __kernel_start[], __rodata_start[], kernel_stack_guard[];

namespace {
using namespace zeton;

void survived() { klog::line("selftest", "NOT CAUGHT"); }
void poke(uint64_t va) { *reinterpret_cast<volatile uint32_t*>(va) = 0; }

alignas(16) uint32_t g_code[4] = { // 一條「返回」指令：可以執行的話會安然回來
#if defined(__x86_64__)
    0xC3,
#elif defined(__aarch64__)
    0xD65F03C0,
#else
    0x00008067,
#endif
};

ZETON_STATE_TEXT(kernel, test_write_text) void t_write_text() { poke(reinterpret_cast<uint64_t>(__kernel_start)); survived(); }
ZETON_STATE_TEXT(kernel, test_write_rodata) void t_write_rodata() { poke(reinterpret_cast<uint64_t>(__rodata_start)); survived(); }
ZETON_STATE_TEXT(kernel, test_write_alias) void t_write_alias() { poke(reinterpret_cast<uint64_t>(mm::p2v(mm::v2p(__kernel_start)))); survived(); }
ZETON_STATE_TEXT(kernel, test_exec_data) void t_exec_data() { reinterpret_cast<void (*)()>(&g_code)(); survived(); }
ZETON_STATE_TEXT(kernel, test_null) void t_null() {
    volatile uint64_t zero = 0; // 不讓編譯器看出是空指標
    (void)*reinterpret_cast<volatile uint32_t*>(zero);
    survived();
}
ZETON_STATE_TEXT(kernel, test_guard) void t_guard() { poke(reinterpret_cast<uint64_t>(kernel_stack_guard) + 4092); survived(); }
[[gnu::noinline]] uint64_t eat_stack(uint64_t n) {
    volatile uint8_t big[512];
    big[n & 511] = uint8_t(n);
    return n ? eat_stack(n - 1) + big[(n * 7) & 511] : 0;
}
ZETON_STATE_TEXT(kernel, test_stack) void t_stack() { klog::dec(eat_stack(100000)); survived(); }

// ---- 模組的動作犯錯：只丟掉那次動作、重新載入那個模組（test_irqoff 例外，要停機）----
// 狀態圖換成多了這些 state 的 gfx.scxml
ZETON_STATE_TEXT(gfx, test_null) void g_null() {
    volatile uint64_t zero = 0;
    (void)*reinterpret_cast<volatile uint32_t*>(zero);
    survived();
}
ZETON_STATE_TEXT(gfx, test_stack) void g_stack() { klog::dec(eat_stack(100000)); survived(); }
ZETON_STATE_TEXT(gfx, test_illegal) void g_illegal() {
#if defined(__x86_64__)
    asm volatile("ud2");
#elif defined(__aarch64__)
    asm volatile("udf #0");
#else
    asm volatile(".word 0");
#endif
    survived();
}
ZETON_STATE_TEXT(gfx, test_helper) void g_helper() { klog::puts(reinterpret_cast<const char*>(uint64_t(16))); survived(); } // 錯在共用函式裡
ZETON_STATE_TEXT(gfx, test_irqoff) void g_irqoff() { arch::irq_disable(); g_null(); } // 關著中斷：當成改到一半的共用資料

ZETON_STATE_ACTION(gfx, test_null, g_null)
ZETON_STATE_ACTION(gfx, test_stack, g_stack)
ZETON_STATE_ACTION(gfx, test_illegal, g_illegal)
ZETON_STATE_ACTION(gfx, test_helper, g_helper)
ZETON_STATE_ACTION(gfx, test_irqoff, g_irqoff)

ZETON_STATE_ACTION(kernel, test_write_text, t_write_text)
ZETON_STATE_ACTION(kernel, test_write_rodata, t_write_rodata)
ZETON_STATE_ACTION(kernel, test_write_alias, t_write_alias)
ZETON_STATE_ACTION(kernel, test_exec_data, t_exec_data)
ZETON_STATE_ACTION(kernel, test_null, t_null)
ZETON_STATE_ACTION(kernel, test_guard, t_guard)
ZETON_STATE_ACTION(kernel, test_stack, t_stack)
} // namespace
