// Zeton — 核心狀態的根（設計 §3.1：為核心熱更新先守的規則）
// 核心的全域狀態都放在這裡，新核心才能從一個地方找到、檢查並接手。只放實體位址或直接對映區的位址，
// 不放函式指標、不放指到 kernel 映像的指標。改欄位要改 kRootVersion。
#pragma once
#include <zeton/aspace.h>
#include <zeton/boot_info.h>
#include <zeton/irq.h>
#include <zeton/thread.h>

namespace zeton {

constexpr uint64_t kRootMagic = 0x544F4F524E45545Aull; // "ZETNROOT"
constexpr uint32_t kRootVersion = 7;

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
    // ---- 中斷（trap::irq 會改，所以是 volatile）----
    volatile uint64_t irqs, timer_irqs;  // 收到的中斷總數、其中計時器的
    volatile uint64_t stray_irqs;        // 沒有人認領的（收到就遮住那條線）
    uint32_t console_irq;       // 0 = 沒有
    volatile uint32_t wake;              // idle 執行緒還沒看到的中斷
    // ---- 權能（zeton/cap.h）----
    cap::CapSlot* root_cnode;   // 要交給 init 的權能表：第 1 格是它自己、16 起是 Untyped
    cap::CapSlot* dying;        // 正在銷毀的 CNode（用第 0 格的 dying_next 串起來）
    uint32_t active_aspace;     // CPU 現在用的（編號＋世代），0 = 只有核心
    // ---- 執行緒（zeton/thread.h）----
    uint32_t thread_ids;
    Thread* current;            // nullptr = 剛剛被銷毀，離開核心時會換人
    uint64_t ready_bits;
    uint64_t slice, slice_end;  // 時間片長度、目前這段到什麼時候（時鐘的原始值）
    uint64_t alarm;             // 設好的鬧鐘，~0 = 沒有
    uint32_t resched;           // 離開核心時換同級的下一條
    Thread* handoff;            // IPC 直接接手的那條：時間片接著用，不重新算
    uint32_t no_fast_ipc;       // 1：測試、量測用。2：steps 不是 0
    uint32_t steps;             // 幾條執行緒正在單步
    volatile uint32_t init_lost; // z-init 全都死了（init::lost）
    uint32_t booted;            // 開到 idle 了
    Thread* timers;             // 設了計時器的執行緒，先到期的在前面
    // ---- 大的表放最後：前面的欄位離開頭 2 KB 以內，RISC-V 一條指令就讀得到 ----
    Queue ready[64];
    aspace::Entry aspaces[aspace::kIds]; // 位址空間（zeton/aspace.h）；0 不用
    uint32_t irq_taken[irq::kMax / 32];  // 哪些中斷線已經交出去（zeton/irq.h）
    cap::CapSlot irq_table[irq::kMax];   // 每條線綁定的 Notification；extra = 訊號位元
};

extern KernelRoot g_root;

} // namespace zeton
