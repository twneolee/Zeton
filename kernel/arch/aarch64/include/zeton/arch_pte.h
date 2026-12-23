// aarch64 頁表項目（4 KiB granule、48 位元、四層）。核心半部走 TTBR1、使用者半部走 TTBR0
#pragma once
namespace zeton::arch {
constexpr bool kSharedRoot = false; // 使用者的頂層頁表也要有核心半部
constexpr int kLevels = 4;
constexpr uint64_t kDirectBase = 0xFFFF800000000000ull, kDirectMax = 64ull << 40;
constexpr uint64_t kAddr = 0x0000FFFFFFFFF000ull;
constexpr uint64_t kApUser = 1ull << 6, kApRo = 2ull << 6, kShInner = 3ull << 8, kAf = 1ull << 10, kNg = 1ull << 11, kPxn = 1ull << 53, kUxn = 1ull << 54;
// MAIR_EL1：0 = Normal WB、1 = Device-nGnRE、2 = Normal NC（framebuffer）
constexpr uint64_t kMair = 0xFF | 0x04ull << 8 | 0x44ull << 16;

constexpr Pte make_table(uint64_t pa) { return pa | 3; }
constexpr Pte make_leaf(uint64_t pa, int level, Prot p) {
    uint64_t v = pa | (level ? 1 : 3) | kAf | uint64_t(p.kind == MemKind::Normal ? 0 : p.kind == MemKind::Device ? 1 : 2) << 2;
    if (p.kind == MemKind::Normal) v |= kShInner;
    if (!p.w) v |= kApRo;
    if (p.user) v |= kApUser | kNg | kPxn | (p.x ? 0 : kUxn); // 核心不能執行使用者頁
    else v |= kUxn | (p.x ? 0 : kPxn);
    return v;
}
constexpr bool pte_present(Pte e) { return e & 1; }
constexpr bool pte_is_leaf(Pte e, int level) { return level == 0 || !(e & 2); }
constexpr bool pte_writable(Pte e) { return !(e & kApRo); }
constexpr bool pte_executable(Pte e) { return !(e & kPxn) || !(e & kUxn); }
constexpr uint64_t pte_pa(Pte e) { return e & kAddr; }
} // namespace zeton::arch
