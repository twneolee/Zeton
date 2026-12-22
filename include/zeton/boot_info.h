// Zeton — 開機資訊（Bootloader → Kernel 的交接結構）
// 由 boot/uefi 與 kernel 共用。修改時兩邊必須一起重新編譯。
#pragma once

#include <stdint.h>

namespace zeton {

constexpr uint64_t kBootInfoMagic = 0x5A45544F4E4F5331ull; // "ZETONOS1"
constexpr uint32_t kBootInfoVersion = 1;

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
constexpr uint32_t kMaxBootModules = 16;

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
};

} // namespace zeton
