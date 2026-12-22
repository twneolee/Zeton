// Zeton — riscv64 架構實作：16550 UART（MMIO，位址由 BootInfo.platform 給）；韌體表格沒寫 UART 時經 SBI 輸出
#include <zeton/arch.h>

namespace {

volatile uint8_t* UART = reinterpret_cast<volatile uint8_t*>(0x10000000);
bool g_sbi = false;

void sbi_putchar(char c) { // SBI legacy console_putchar（EID 1）
    register long a0 asm("a0") = uint8_t(c);
    register long a7 asm("a7") = 1;
    asm volatile("ecall" : "+r"(a0) : "r"(a7) : "memory");
}

} // namespace

namespace zeton::arch {

void early_console_init(const PlatformInfo* p) {
    if (p) {
        UART = p->console == ConsoleKind::Mmio16550 ? reinterpret_cast<volatile uint8_t*>(p->console_base) : nullptr;
        g_sbi = p->console == ConsoleKind::Sbi;
    }
    if (!UART) return;
    UART[1] = 0x00; // 關中斷
    UART[3] = 0x80; // DLAB
    UART[0] = 0x01; // 除數（QEMU / 模擬器不在意鮑率）
    UART[1] = 0x00;
    UART[3] = 0x03; // 8N1
    UART[2] = 0x07; // FIFO
}

void early_console_putc(char c) {
    if (c == '\n') early_console_putc('\r');
    if (g_sbi) { sbi_putchar(c); return; }
    if (!UART) return;
    while ((UART[5] & 0x20) == 0) cpu_relax();
    UART[0] = uint8_t(c);
}

void cpu_relax() { asm volatile("nop"); }

[[noreturn]] void halt_forever() {
    for (;;) asm volatile("wfi");
}

} // namespace zeton::arch
