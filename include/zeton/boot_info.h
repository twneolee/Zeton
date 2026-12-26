// Zeton — 開機資訊（Bootloader → Kernel 的交接結構）
// 由 boot/uefi 與 kernel 共用。修改時兩邊必須一起重新編譯。
#pragma once

#include <stdint.h>

namespace zeton {

constexpr uint64_t kBootInfoMagic = 0x5A45544F4E4F5331ull; // "ZETONOS1"
constexpr uint32_t kBootInfoVersion = 2;   // 2：開機檔 64 個、dtb、kernel_phys、flags、PlatformInfo

enum class PixelFormat : uint32_t {
    RGBX8 = 0,   // PixelRedGreenBlueReserved8BitPerColor
    BGRX8 = 1,   // PixelBlueGreenRedReserved8BitPerColor
    Other = 2,
};

struct Framebuffer {
    uint64_t base;           // 實體位址
    uint64_t size;           // 位元組
    uint32_t width;
    uint32_t height;
    uint32_t pixels_per_line;
    PixelFormat format;
};

enum class MemoryType : uint32_t {
    Usable = 0,          // 可自由使用
    Reserved = 1,
    AcpiReclaim = 2,
    AcpiNvs = 3,
    Mmio = 4,
    BootloaderReclaim = 5, // loader 使用過、kernel 接手後可回收
    KernelImage = 6,
    BootModules = 7,     // SCXML 等開機模組資料
    TraceDevice = 8,     // SCXML trace 裝置（MMIO，格式見 zeton/trace.h；只有模擬器提供）
};

struct MemoryRegion {
    uint64_t base;
    uint64_t pages;      // 4 KiB pages
    MemoryType type;
    uint32_t _pad;
};

// 開機時由 loader 載入記憶體的檔案（例如 *.scxml 狀態圖）
struct BootModule {
    uint64_t base;
    uint64_t size;
    char name[48];       // 例如 "boot.scxml"
};

constexpr uint32_t kMaxMemoryRegions = 256;
constexpr uint32_t kMaxBootModules = 64;     // BootInfo 裡放得下的
constexpr uint32_t kMaxAllModules = 192;     // 第 65 個起接在 BootInfo 後面（boot_module）：前面的位置不動，舊的 loader、模擬器照樣能用

// ---- 硬體資訊 ----
// loader 從 ACPI／DTB 解析，模擬器直接填；kernel 自己不解析韌體表格。
enum class ConsoleKind : uint32_t {
    None = 0,
    Pc16550 = 1,   // console_base 是 I/O port
    Mmio16550 = 2, // 暫存器間隔 1 byte
    Pl011 = 3,
    Sbi = 4,       // RISC-V：找不到 UART 時經 SBI 韌體輸出（console_base 不用）
};
enum class IrqChip : uint32_t { None = 0, Apic = 1, GicV2 = 2, GicV3 = 3, Plic = 4 };

struct PlatformInfo {
    ConsoleKind console;
    IrqChip irqchip;
    uint64_t console_base;    // 實體位址
    uint64_t irqchip_base[3]; // Apic：LAPIC、IOAPIC；GicV2：GICD、GICC；GicV3：GICD、GICR；Plic：PLIC、0、開機那顆的 S-mode context
    uint64_t clock_hz;        // TSC／CNTFRQ_EL0／timebase-frequency；0 = 不知道
    uint32_t timer_irq;       // ARM：虛擬計時器的 INTID；其他架構 0
    uint32_t console_irq;     // GIC 的 INTID／PLIC 來源／GSI；0 = 不知道
    uint32_t irq_count;       // PLIC 的來源數 + 1；其他架構 0（問中斷控制器自己）
    uint32_t _pad;
};

constexpr uint32_t kBootFlagHandedOver = 1u << 1, kBootFlagStopped = 1u << 2; // 收日誌的開機：韌體自己交出控制權，或看門狗跳過它
constexpr uint32_t kBootFlagMemoryMapTruncated = 1u << 0; // 記憶體地圖超過 kMaxMemoryRegions，後面的沒放進來

struct BootInfo {
    uint64_t magic;
    uint32_t version;
    uint32_t arch;                // 0 = x86_64, 1 = aarch64, 2 = riscv64

    Framebuffer framebuffer;
    uint64_t acpi_rsdp;           // 0 = 未找到

    uint32_t memory_region_count;
    uint32_t boot_module_count;
    MemoryRegion memory[kMaxMemoryRegions];
    BootModule modules[kMaxBootModules];

    uint64_t dtb;                 // 實體位址，0 = 沒有
    uint64_t kernel_phys;         // kernel 實際載入的位址
    uint32_t flags;               // kBootFlag*
    uint32_t _pad;
    PlatformInfo platform;
};

// 寫 BootInfo 的有四處，改格式要一起改：boot/uefi/main.cpp、emulator/web/js/core/boot-zeton.js、
// vm-native/src/zeton_boot.h（rvboard.c、armboard.c 用）、boot/uefi/test/host/mock_uefi.cpp
static_assert(sizeof(PlatformInfo) == 64);
static_assert(__builtin_offsetof(BootInfo, memory) == 64);
static_assert(__builtin_offsetof(BootInfo, modules) == 6208);
static_assert(__builtin_offsetof(BootInfo, dtb) == 10304);
static_assert(sizeof(BootInfo) == 10392);

constexpr uint64_t kBootInfoSpan = sizeof(BootInfo) + (kMaxAllModules - kMaxBootModules) * sizeof(BootModule); // 連同後面接著的
inline BootModule& boot_module(BootInfo& bi, uint32_t i) { return i < kMaxBootModules ? bi.modules[i] : reinterpret_cast<BootModule*>(&bi + 1)[i - kMaxBootModules]; }
inline const BootModule& boot_module(const BootInfo& bi, uint32_t i) { return boot_module(const_cast<BootInfo&>(bi), i); }

} // namespace zeton
