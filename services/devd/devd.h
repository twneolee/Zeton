// z-devd 內部：找裝置的工具（devd.cpp 是那張圖的 class，其他檔案只做事、不送 event）
#pragma once
#include <zeton/device.h>
#include <zeton/service.h>
#include <zeton/sys.h>

using namespace zeton;

// ---- 看實體位址。都是韌體給的，不能相信：看不到就回 0，長度由叫的人檢查 ----
namespace phys {
volatile uint8_t* at(uint64_t addr, bool write = false);     // nullptr = z-init 不給（不是裝置的位址）。最多同時看 8 頁，再看別的就換掉最舊的
volatile uint8_t* big(uint64_t addr);                        // 同上，2 MB 一格、可以寫
uint8_t u8(uint64_t addr);
uint32_t u32(uint64_t addr);                                 // 一個 byte 一個 byte 讀：表格不一定對齊
uint64_t u64(uint64_t addr);
}

bool known(svc::Bus bus, uint64_t where, uint32_t id); // 上一輪報過了：驅動可能正在用，不要再去動它

struct Host {                         // 一個 PCI 控制器
    uint64_t ecam;                    // 0 = 沒有（x86 走 0xCF8／0xCFC）
    uint8_t first, last;              // 哪幾條匯流排
    uint8_t coherent;
    uint8_t msi;                      // 1 = 核心分得出 MSI 的中斷（只有 x86）；不行就用線，MSI-X 不打開
    uint8_t ways;                     // DTB 的 interrupt-map 有幾筆；0 = 不知道怎麼接
    struct Way { uint32_t child, pin, irq; } way[128]; // child = (裝置 & mask) << 11
    uint32_t mask;
};

struct Found {                        // 找到的，等著回報
    svc::Device d[svc::kMaxDevices];
    uint32_t count, lost;             // lost：放不下的
    svc::Device* add();
};
extern Found g_found;

void name(svc::Device& d, const char* a, uint32_t x);        // kind = a + 十進位
void name(svc::Device& d, const char* a, uint32_t x, uint32_t y); // 兩個都是四位十六進位

// 表。false = 沒有，或壞了
bool read_acpi(uint64_t rsdp, Host& host);
bool read_dtb(uint64_t dtb, uint32_t arch, Host& host, bool& has_host); // virtio-mmio 直接放進 g_found
// PCI。false = 沒有
bool scan_pci(const Host& host);
