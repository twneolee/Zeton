// Zeton — 頁表的共用定義。各架構的項目格式在 arch/<架構>/include/zeton/arch_pte.h
// 三架構都用 4 KiB 頁、每張表 512 項；核心半部的表結構相同，只差層數（RISC-V Sv39 三層，其他四層）。
#pragma once
#include <stdint.h>

namespace zeton {

constexpr uint64_t kPageSize = 4096;
constexpr uint64_t kLargePage = 2 * 1024 * 1024;

using Pte = uint64_t;
enum class MemKind : uint8_t { Normal, Device, WriteCombine };
struct Prot {
    bool w, x, user;
    MemKind kind;
};

constexpr Prot kProtRX{false, true, false, MemKind::Normal};
constexpr Prot kProtR{false, false, false, MemKind::Normal};
constexpr Prot kProtRW{true, false, false, MemKind::Normal};

} // namespace zeton

#include <zeton/arch_pte.h>
// arch_pte.h 提供（namespace zeton::arch，全部 constexpr）：
//   int      kLevels                          頁表層數；level 0 = 4 KiB 頁、1 = 2 MiB
//   uint64_t kDirectBase、kDirectMax          直接對映區起點、最多多大
//   Pte      make_table(pa)、make_leaf(pa, level, Prot)   global = 核心頁（不分位址空間）
//   bool     pte_present、pte_is_leaf(pte, level)、pte_writable、pte_executable；uint64_t pte_pa

namespace zeton {
constexpr unsigned table_index(uint64_t va, int level) { return unsigned(va >> (12 + 9 * level)) & 511; }
} // namespace zeton
