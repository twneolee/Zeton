// Zeton — 核心狀態的根（設計 §3.1：為核心熱更新先守的規則）
// 核心的全域狀態都放在這裡，新核心才能從一個地方找到、檢查並接手。只放實體位址或直接對映區的位址，
// 不放函式指標、不放指到 kernel 映像的指標。改欄位要改 kRootVersion。
#pragma once
#include <zeton/boot_info.h>

namespace zeton {

constexpr uint64_t kRootMagic = 0x544F4F524E45545Aull; // "ZETNROOT"
constexpr uint32_t kRootVersion = 2;

struct KernelRoot {
    uint64_t magic;
    uint32_t version, size;
    // ---- 記憶體 ----
    uint64_t kernel_phys;       // kernel 映像的實體起點
    uint64_t page_root;         // 核心頁表根的實體位址
    uint64_t boot_info;         // BootInfo 的實體位址
    uint64_t frame_lo, frame_next, frame_hi; // 開機期頁框配置器：[lo, hi) 從 next 往上給
    uint64_t mmio_next;         // 裝置視窗下一個可用位址
    uint64_t direct_end;        // 直接對映區涵蓋到的實體位址
    // ---- 中斷（trap_irq 會改，所以是 volatile）----
    volatile uint64_t irqs, timer_irqs;  // 收到的中斷總數、其中計時器的
    volatile uint64_t stray_irqs;        // 沒有人認領的（收到就遮住那條線）
    uint32_t console_irq;       // 0 = 沒有
    volatile uint32_t wake;              // kmod 還沒看到的中斷
};

extern KernelRoot g_root;

} // namespace zeton
