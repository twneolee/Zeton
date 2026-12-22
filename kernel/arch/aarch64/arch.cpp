// Zeton — aarch64 架構實作：PL011 UART（位址由 BootInfo.platform 給）
#include <zeton/arch.h>

extern "C" void zeton_arch_drop_low(uint64_t delta);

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

void early_console_remap(void* regs) { UART = static_cast<volatile uint32_t*>(regs); }
void cpu_init() {} // VBAR、SCTLR 在 entry.S 設好
void drop_low_mappings(uint64_t delta) { zeton_arch_drop_low(delta); }
void tlb_sync_new() { asm volatile("dsb ishst\n isb"); }

void cpu_relax() { asm volatile("yield"); }

[[noreturn]] void halt_forever() {
    for (;;) asm volatile("wfi");
}

} // namespace zeton::arch

// 例外（entry.S 的向量表）：kind 0 同步、1 IRQ、2 FIQ、3 SError；+4 = 從 EL0 來
extern "C" [[noreturn]] void zeton_arch_exception(uint64_t kind, uint64_t esr, uint64_t elr, uint64_t far) {
    using zeton::Fault;
    uint32_t ec = uint32_t(esr >> 26) & 0x3F;
    if ((kind & 3) == 0 && (ec == 0x20 || ec == 0x21)) zeton::fatal_trap(Fault::Exec, "instruction abort", esr, elr, far);
    if ((kind & 3) == 0 && (ec == 0x24 || ec == 0x25)) zeton::fatal_trap(esr & 1 << 6 ? Fault::Write : Fault::Read, "data abort", esr, elr, far);
    if ((kind & 3) == 0 && ec == 0) zeton::fatal_trap(Fault::Illegal, "undefined instruction", esr, elr, 0);
    static const char* const names[] = {"sync exception", "unexpected IRQ", "unexpected FIQ", "SError"};
    zeton::fatal_trap(Fault::Other, names[kind & 3], esr, elr, far);
}
