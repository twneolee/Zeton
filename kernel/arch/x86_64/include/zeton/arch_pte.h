// x86_64 頁表項目（四層）
#pragma once
namespace zeton::arch {
constexpr bool kSharedRoot = true; // 使用者的頂層頁表也要有核心半部
constexpr int kLevels = 4;
constexpr uint64_t kDirectBase = 0xFFFF800000000000ull, kDirectMax = 64ull << 40;
constexpr uint64_t P = 1, RW = 2, US = 4, PWT = 8, PCD = 16, A = 32, D = 64, PS = 128, G = 256, NX = 1ull << 63;
constexpr uint64_t kAddr = 0x000FFFFFFFFFF000ull;

constexpr Pte make_table(uint64_t pa) { return pa | P | RW | US; } // 權限由葉節點決定
constexpr Pte make_leaf(uint64_t pa, int level, Prot p) {
    uint64_t v = pa | P | A | D | (p.w ? RW : 0) | (p.x ? 0 : NX) | (p.user ? US : G) | (level ? PS : 0);
    if (p.kind == MemKind::Device) v |= PCD | PWT;     // PAT 第 3 項：UC
    if (p.kind == MemKind::WriteCombine) v |= PWT;     // PAT 第 1 項：cpu_init 改成 WC（沒有 PAT 就是 WT）
    return v;
}
constexpr bool pte_present(Pte e) { return e & P; }
constexpr bool pte_is_leaf(Pte e, int level) { return level == 0 || (e & PS); }
constexpr bool pte_writable(Pte e) { return e & RW; }
constexpr bool pte_executable(Pte e) { return !(e & NX); }
constexpr uint64_t pte_pa(Pte e) { return e & kAddr; }
} // namespace zeton::arch
