// Zeton — 故意犯錯的測試動作
// 平常用不到：測試把開機檔的 kernel.scxml 換成多了 test_* state 的版本（emulator/tests/zeton-mm.test.mjs、
// scripts/test-qemu.sh），進入那個 state 就犯錯，確認真的會故障、而且報得出是哪個 state。
#include <zeton/arch.h>
#include <zeton/cap.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>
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

// ---- 權能：在真的 RAM 上走一遍（完整的隨機測試在主機端，test/host/cap_test.cpp）----
// 排在 ipc 之後。順便量兩個最長的不可中斷時間
const char* caps_check() {
    using namespace cap;
    CapSlot *root = g_root.root_cnode, *ut = nullptr;
    for (uint64_t i = 16; i < 1ull << root->size_bits; ++i)
        if (CapSlot* s = slot(root, i); s->type == Type::Untyped && s->size_bits >= 24 && (!ut || s->size_bits < ut->size_bits)) ut = s;
    if (!ut) return "no 16 MiB untyped";
    // 交出去的 RAM 不能互相重疊，也不能碰到核心自己、開機檔、頁表、權能表
    const BootInfo& bi = *mm::boot();
    auto hits = [&](uint64_t lo, uint64_t hi, uint64_t skip) {
        for (uint64_t i = 16; i < 1ull << root->size_bits; ++i) {
            CapSlot* s = slot(root, i);
            if (i != skip && s->type == Type::Untyped && s->object < hi && lo < s->object + (1ull << s->size_bits)) return true;
        }
        return false;
    };
    for (uint32_t i = 0; i < bi.memory_region_count; ++i)
        if (const MemoryRegion& r = bi.memory[i]; r.type != MemoryType::Usable && r.type != MemoryType::BootloaderReclaim && hits(r.base, r.base + r.pages * 4096, 0)) return "untyped covers reserved memory";
    if (hits(g_root.frame_lo, mm::v2p(reinterpret_cast<void*>(root->object)) + (sizeof(CapSlot) << root->size_bits), 0)) return "untyped covers kernel tables";
    for (uint64_t i = 16; i < 1ull << root->size_bits; ++i)
        if (CapSlot* s = slot(root, i); s->type == Type::Untyped && ((s->object & ((1ull << s->size_bits) - 1)) || hits(s->object, s->object + (1ull << s->size_bits), i))) return "untypeds overlap or are misaligned";
    auto at = [&](uint64_t i) { return slot(root, i); };
    constexpr uint64_t A = 4000;
    uint64_t t0 = arch::now();
    if (retype(ut, Type::Frame, 21, root, A, 1) != Status::Ok) return "retype 2 MiB frame";
    uint64_t t1 = arch::now();
    auto* p = static_cast<volatile uint64_t*>(mm::p2v(at(A)->object));
    for (uint64_t i = 0; i < (2ull << 20) / 8; ++i) { if (p[i]) return "frame not zeroed"; p[i] = ~0ull; }
    if (at(A)->object != ut->object || revoke(ut) != Status::Ok || at(A)->type != Type::Null) return "revoke";
    // 同一塊再切：要重新清過零。1024 格的 CNode 填滿權能，再整個撤掉
    if (retype(ut, Type::CNode, 10, root, A, 1) != Status::Ok || at(A)->object != reinterpret_cast<uint64_t>(p)) return "reuse";
    for (uint64_t i = 0; i < 1024; ++i) if (slot(at(A), i)->type != Type::Null) return "cnode not empty";
    if (retype(ut, Type::Endpoint, 0, root, A + 1, 1) != Status::Ok) return "endpoint";
    for (uint64_t i = 0; i < 1024; ++i) if (mint(slot(at(A), i), at(A + 1), kWrite, uint32_t(i + 1)) != Status::Ok) return "mint";
    if (slot(at(A), 1023)->badge != 1024 || slot(at(A), 5)->rights != kWrite) return "badge";
    uint32_t calls = 0;
    uint64_t worst = 0;
    for (;; ++calls) {
        uint64_t a = arch::now();
        Status s = revoke(ut);
        uint64_t d = arch::now() - a;
        if (d > worst) worst = d;
        if (s == Status::Ok) break;
        if (s != Status::Again || calls > 100) return "revoke does not finish";
    }
    if (calls < 10 || has_children(ut) || g_root.dying || at(A)->type != Type::Null) return "revoke left something";
    uint64_t hz = mm::boot()->platform.clock_hz / 1000000;
    klog::puts("[selftest] zero 2 MiB: ");
    klog::dec((t1 - t0) / (hz ? hz : 1));
    klog::puts(" us, longest revoke step: ");
    klog::dec(worst / (hz ? hz : 1));
    klog::puts(" us\n");
    return nullptr;
}
ZETON_STATE_TEXT(kernel, test_caps) void t_caps() {
    const char* e = caps_check();
    klog::puts(e ? "[selftest] caps FAILED: " : "[selftest] caps ok\n");
    if (e) klog::line("", e);
}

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
ZETON_STATE_ACTION(kernel, test_caps, t_caps)
} // namespace
