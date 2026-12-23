// riscv64 頁表項目（Sv39，三層）
#pragma once
namespace zeton::arch {
constexpr bool kSharedRoot = true; // 使用者的頂層頁表也要有核心半部
constexpr int kLevels = 3;
constexpr uint64_t kDirectBase = 0xFFFFFFC000000000ull, kDirectMax = 128ull << 30;
constexpr uint64_t V = 1, R = 2, W = 4, X = 8, U = 16, G = 32, A = 64, D = 128;
constexpr uint64_t kSatpSv39 = 8ull << 60;

constexpr Pte make_table(uint64_t pa) { return (pa >> 12) << 10 | V; }
constexpr Pte make_leaf(uint64_t pa, int, Prot p) { // 記憶體種類由平台的 PMA 決定；A、D 先設好（硬體不一定會自己設）
    return (pa >> 12) << 10 | V | R | A | D | (p.w ? W : 0) | (p.x ? X : 0) | (p.user ? U : G);
}
constexpr bool pte_present(Pte e) { return e & V; }
constexpr bool pte_is_leaf(Pte e, int) { return e & (R | W | X); }
constexpr bool pte_writable(Pte e) { return e & W; }
constexpr bool pte_executable(Pte e) { return e & X; }
constexpr uint64_t pte_pa(Pte e) { return (e >> 10 & ((1ull << 44) - 1)) << 12; }
} // namespace zeton::arch
