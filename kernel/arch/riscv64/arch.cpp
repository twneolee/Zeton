// Zeton — riscv64 架構實作：16550 UART（記憶體映射，QEMU virt 與 Zeton 模擬器同為 0x1000_0000）
#include <zeton/arch.h>

namespace {

volatile uint8_t* const UART = reinterpret_cast<volatile uint8_t*>(0x10000000);

} // namespace

namespace zeton::arch {

void early_console_init() {
    UART[1] = 0x00; // 關中斷
    UART[3] = 0x80; // DLAB
    UART[0] = 0x01; // 除數（QEMU / 模擬器不在意鮑率）
    UART[1] = 0x00;
    UART[3] = 0x03; // 8N1
    UART[2] = 0x07; // FIFO
}

void early_console_putc(char c) {
    if (c == '\n') early_console_putc('\r');
    while ((UART[5] & 0x20) == 0) cpu_relax();
    UART[0] = uint8_t(c);
}

void cpu_relax() { asm volatile("nop"); }

[[noreturn]] void halt_forever() {
    for (;;) asm volatile("wfi");
}

} // namespace zeton::arch
