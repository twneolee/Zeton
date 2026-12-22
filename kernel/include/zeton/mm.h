// Zeton — 核心的位址空間（設計：docs/claude/Zeton-階段一-微核心原型設計.md §5）
//
//   kDirectBase 起          直接對映區：全部 RAM（可寫、不可執行；kernel 的唯讀段在這裡也是唯讀）
//   0xFFFF_FFF0_0000_0000   裝置視窗 4 GiB（map_mmio）
//   0xFFFF_FFFF_8020_0000   kernel 映像：.text RX、.rodata R、其餘 RW
// 低半部（使用者空間）開機後沒有任何對映，讀空指標一定故障。
#pragma once
#include <zeton/boot_info.h>
#include <zeton/paging.h>

namespace zeton::mm {

constexpr uint64_t kMmioBase = 0xFFFFFFF000000000ull;
constexpr uint64_t kMmioSize = 4ull << 30;
constexpr uint64_t kImageBase = 0xFFFFFFFF80200000ull;

// 建正式頁表並切換過去。bi 是實體位址（暫時頁表的恆等對映）；成功後用 boot()。
// 失敗回傳原因（還在暫時頁表上，主控台還能用）
const char* init(const BootInfo* bi, uint64_t kernel_phys);
const BootInfo* boot();                 // BootInfo（直接對映區）

void* p2v(uint64_t pa);                 // RAM 的實體位址 → 直接對映區
uint64_t v2p(const void* va);           // 直接對映區或 kernel 映像的位址 → 實體位址

// 對映裝置暫存器／framebuffer；裝置視窗用完回傳 nullptr。不能拿來對映 RAM
void* map_mmio(uint64_t pa, uint64_t size, MemKind kind = MemKind::Device);

struct Audit {
    uint64_t rx = 0, ro = 0, rw = 0;    // kernel 映像各種權限的位元組數
    uint64_t direct = 0, mmio = 0;
    uint32_t tables = 0;                // 頁表頁數
    uint32_t bad = 0;                   // 違反 W^X：可寫又可執行，或 .text／.rodata 有可寫的別名
};
Audit audit();                          // 走一遍整個核心半部的頁表
uint64_t frames_used();                 // 開機期配置器用掉的頁數

} // namespace zeton::mm
