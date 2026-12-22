// Zeton — 架構抽象層（每個平台在 kernel/arch/<arch>/ 實作）
#pragma once
#include <stdint.h>
#include <zeton/boot_info.h>

namespace zeton::arch {

// 照 BootInfo.platform 開主控台；nullptr（BootInfo 不能用）時用各架構的慣例位址，至少印得出錯誤
void early_console_init(const PlatformInfo* p);
void early_console_putc(char c);
[[noreturn]] void halt_forever();
void cpu_relax();

} // namespace zeton::arch
