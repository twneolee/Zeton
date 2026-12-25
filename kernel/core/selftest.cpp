// Zeton — 故意犯錯的測試用的工具。犯錯的 state（test_*）在 kernel.cpp、netd.cpp：
// 平常用不到，測試把開機檔的圖換成多了 test_* state 的版本（emulator/tests/zeton-mm.test.mjs、scripts/test-qemu.sh），
// 進入那個 state 就犯錯，確認真的會故障、而且報得出是哪個 state。
#include "selftest.h"
#include <zeton/arch.h>
#include <zeton/cap.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>

namespace zeton::selftest {

void survived() { klog::line("selftest", "NOT CAUGHT"); }

alignas(16) static uint32_t g_code[4] = { // 一條「返回」指令：可以執行的話會安然回來
#if defined(__x86_64__)
    0xC3,
#elif defined(__aarch64__)
    0xD65F03C0,
#else
    0x00008067,
#endif
};
void* code() { return &g_code; }

uint64_t eat_stack(uint64_t n) {
    volatile uint8_t big[512];
    big[n & 511] = uint8_t(n);
    return n ? eat_stack(n - 1) + big[(n * 7) & 511] : 0;
}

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

} // namespace zeton::selftest
