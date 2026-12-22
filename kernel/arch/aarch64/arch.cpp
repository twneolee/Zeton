// Zeton — aarch64 架構實作：PL011 UART（位址由 BootInfo.platform 給）
#include <zeton/arch.h>
#include <zeton/klog.h>

namespace {

volatile uint32_t* UART = reinterpret_cast<volatile uint32_t*>(0x09000000);
constexpr int DR = 0x00 / 4, FR = 0x18 / 4, IBRD = 0x24 / 4, FBRD = 0x28 / 4, LCRH = 0x2c / 4, CR = 0x30 / 4, IMSC = 0x38 / 4;
constexpr uint32_t FR_TXFF = 1u << 5;

} // namespace

namespace zeton::arch {

void early_console_init(const PlatformInfo* p) {
    if (p) UART = p->console == ConsoleKind::Pl011 ? reinterpret_cast<volatile uint32_t*>(p->console_base) : nullptr;
    if (!UART) return;
    UART[CR] = 0;              // 停用後再設定
    UART[IMSC] = 0;            // 不用中斷
    UART[IBRD] = 13;           // 24 MHz / (16 × 115200) ≈ 13.02
    UART[FBRD] = 1;
    UART[LCRH] = 0x70;         // 8N1、FIFO
    UART[CR] = 0x301;          // UARTEN | TXE | RXE
}

void early_console_putc(char c) {
    if (!UART) return;
    if (c == '\n') early_console_putc('\r');
    while (UART[FR] & FR_TXFF) cpu_relax();
    UART[DR] = uint8_t(c);
}

void cpu_relax() { asm volatile("yield"); }

[[noreturn]] void halt_forever() {
    for (;;) asm volatile("wfi");
}

} // namespace zeton::arch

// 同步例外／SError：印出 ESR、ELR、FAR 後停住（entry.S 的向量表呼叫）
extern "C" [[noreturn]] void zeton_arch_exception(uint64_t kind, uint64_t esr, uint64_t elr, uint64_t far) {
    using namespace zeton;
    klog::puts("\n[trap] ");
    klog::puts((kind & 3) == 3 ? "SError" : "sync exception");
    klog::puts((kind & 4) ? " from EL0" : " at EL1");
    klog::puts("  ESR=");
    klog::hex(esr);
    klog::puts(" (EC=");
    klog::hex(esr >> 26);
    klog::puts(")  ELR=");
    klog::hex(elr);
    klog::puts("  FAR=");
    klog::hex(far);
    klog::puts("\n");
    arch::halt_forever();
}
