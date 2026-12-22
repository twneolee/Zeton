// Zeton UEFI Loader — 從韌體表格找出硬體資訊（PlatformInfo）
// 只讀記憶體、不呼叫 UEFI，所以主機端可以單獨測（test/host/platform_test.cpp）。
// 兩個函式都只填還是空的欄位：先 ACPI、再 DTB，缺的互補。表格壞掉就略過，不會讀到長度以外。
#pragma once
#include <zeton/boot_info.h>

namespace loader {

// arch：BootInfo::arch。回傳 false = 沒有可用的表格
bool platform_from_acpi(uint64_t rsdp, uint32_t arch, zeton::PlatformInfo& p);
bool platform_from_dtb(uint64_t dtb, uint32_t arch, zeton::PlatformInfo& p);

const char* console_name(zeton::ConsoleKind k);
const char* irqchip_name(zeton::IrqChip k);

} // namespace loader
