// Zeton — 裝置（階段二 §8.1）：z-devd 回報的樣子、z-init 的裝置表、怎麼停下來。
//
// z-devd（services.xml 的 <need devices="1"/>）用 kCallDevice 找 z-init：先問表在哪裡（Info），看哪一頁就請它對映（Map），
// 找到一個報一個（Report，內容在共用的那一頁）。z-init 收下才回覆；用「在哪裡」（where）認裝置，同一個報兩次也只算一個。
// z-init 不認得裝置：要停、要開，都是照著 Step 做。
#pragma once
#include <zeton/service_abi.h>

namespace zeton::svc {

constexpr uint32_t kCallDevice = 4;       // 對 kSlotInit 做 Call 的 label。MR1 = DeviceOp，MR2 起是參數。回覆 label 0 = 做了
enum class DeviceOp : uint8_t {
    Info = 1,         // → MR1 = ACPI RSDP、MR2 = DTB（實體位址，0 = 沒有）、MR3 = 架構
    Map,              // MR2 = 實體位址、MR3 = 第幾格窗口、MR4 = 1 要能寫。大窗口（kBigWindows）一格 2 MB，小的 4 KB
    Report,           // 內容在 DevicePage。失敗 = 表滿了
    Known,            // MR2 = Bus、MR3 = where、MR4 = 廠商 | 編號 << 16。做了 = 已經報過：驅動可能正在用，不要碰它
    Finished,         // 這一輪報完了
};
// 只有 z-devd 有的對映：共用頁、小窗口接在後面；大窗口各佔 2 MB
constexpr uint64_t kDevicePageVa = 0x56000000, kSmallWindowVa = 0x56001000, kBigWindowVa = 0x56200000;
constexpr uint32_t kBigWindows = 4, kSmallWindows = 8; // 窗口編號：0–3 大的、4–11 小的
constexpr uint32_t kSlotPorts = 15;       // z-devd（x86）：0xCF8–0xCFF，看 PCI 設定空間
constexpr uint32_t kMaxDevices = 48;

enum class Space : uint8_t { Memory, Port, PciConfig }; // PciConfig：x86 的 0xCF8／0xCFC，addr = 匯流排 << 16 | 裝置 << 11 | 功能 << 8 | 第幾個 byte
struct Step {         // 寫 value；再讀，讀到 (值 & mask) == want 才算好。mask = 0：不用讀
    uint64_t addr;
    Space space;
    uint8_t width;    // 1、2、4
    uint16_t _pad;
    uint32_t value, mask, want;
};
static_assert(sizeof(Step) == 24);

enum class Bus : uint8_t { None, Pci, Mmio };
constexpr uint32_t kMaxSteps = 4, kMaxRegions = 6;
struct Device {
    char kind[20];                        // 給 services.xml 的 device="…" 比的："virtio:2"、"pci:8086:10d3"
    Bus bus;
    uint8_t stops, starts;                // 幾步。stops = 0：不知道怎麼停，不給它 DMA 記憶體
    uint8_t coherent;                     // 1 = DMA 和 cache 一致
    uint64_t where;                       // 認裝置用的。Pci：匯流排 << 16 | 裝置 << 11 | 功能 << 8；Mmio：暫存器的實體位址
    uint16_t vendor, device;
    uint32_t class_code;                  // PCI 的類別（24 位元）；沒有是 0
    struct Region { uint64_t base; uint32_t size; uint8_t port, _pad[3]; } region[kMaxRegions]; // size = 0：沒有，或沒有去量
    // virtio：legacy = 1 舊版（PCI 是 region 0 的 port，MMIO 是同一塊暫存器）。part：新版 PCI 的四塊暫存器在哪裡
    uint8_t legacy, irq_known, msix_region, _pad;
    uint32_t irq;                         // 接在中斷控制器的哪一條線；irq_known = 0：不知道或不一定對
    uint32_t msix_count, msix_offset;     // MSI-X 的表：幾格、在 msix_region 的哪裡。0 格 = 沒有
    enum Part { Common, Notify, Isr, Config, kParts };
    struct { uint32_t offset, length; uint8_t region, _pad[3]; } part[kParts];
    uint32_t notify_multiplier, _pad2;
    Step stop[kMaxSteps], start[kMaxSteps]; // 停下來；給驅動以前打開（z-init 不認得裝置，照做就好）
};
static_assert(sizeof(Device) % 8 == 0 && sizeof(Device) <= 512);
struct DevicePage { Device device; };

// ---- 給驅動的（services.xml 的 <need device="…" dma="…"/>）：唯讀的一頁 ----
enum class IrqKind : uint32_t { Poll, Message, Line }; // Poll：沒有中斷，自己每 10 ms 看一次。Message：把 irq_addr、irq_data 寫進 MSI-X 的那一格
struct Driver {
    uint64_t magic;                       // kDriverMagic
    uint32_t present;                     // 0 = 沒有這種裝置，下面都沒有
    IrqKind irq;
    uint64_t irq_addr;
    uint32_t irq_data, dma_size;
    uint64_t dma_phys;                    // DMA 記憶體的實體位址（連續的），對映在 kDmaVa
    uint64_t region_va[kMaxRegions];      // 每一塊暫存器對映在哪裡；0 = 沒有，或是 port（用 kSlotPorts，port 號碼照 Device）
    Device device;
};
constexpr uint64_t kDriverMagic = 0x564952445F54455Aull; // "ZET_DRIV"
constexpr uint64_t kDriverVa = 0x58000000, kDmaVa = 0x58200000, kRegionVa = 0x59000000; // 暫存器：第 r 塊在 kRegionVa + r × 1 MB

} // namespace zeton::svc
