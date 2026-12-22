// Zeton — 架構抽象層（每個平台在 kernel/arch/<arch>/ 實作）
#pragma once
#include <stdint.h>

namespace zeton::arch {

void early_console_init();          // x86_64: COM1 16550；aarch64: PL011；riscv64: SBI console
void early_console_putc(char c);
[[noreturn]] void halt_forever();
void cpu_relax();

} // namespace zeton::arch
