// Zeton — aarch64 架構實作：PL011 UART（位址由 BootInfo.platform 給）
#include <zeton/arch.h>
#include <zeton/klog.h>
#include <zeton/trap.h>

void zeton_arch_irq(); // irq.cpp
extern "C" void zeton_arch_drop_low(uint64_t delta);

namespace {

volatile uint32_t* UART = reinterpret_cast<volatile uint32_t*>(0x09000000);
constexpr int DR = 0x00 / 4, FR = 0x18 / 4, IBRD = 0x24 / 4, FBRD = 0x28 / 4, LCRH = 0x2c / 4, CR = 0x30 / 4, IMSC = 0x38 / 4, ICR = 0x44 / 4;
constexpr uint32_t FR_RXFE = 1u << 4, FR_TXFF = 1u << 5;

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

void early_console_rx_irq() { if (UART) UART[IMSC] = 1u << 4 | 1u << 6; } // 收到字、收到一半停了
int early_console_getc() {
    if (!UART) return -1;
    if (UART[FR] & FR_RXFE) { UART[ICR] = 1u << 4 | 1u << 6; return -1; }
    return UART[DR] & 0xFF;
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

// entry.S 的向量表呼叫；kind 的意思見那裡
extern "C" void zeton_arch_trap(zeton::arch::Context* c, uint64_t kind, uint64_t esr, uint64_t far) {
    using namespace zeton;
    if (kind == 1) return zeton_arch_irq();
    static const char* const names[] = {"sync exception", "unexpected IRQ", "FIQ", "SError"};
    FaultInfo f{Fault::Other, kind != 0, names[kind & 3], esr, far};
    if ((kind & 3) == 0) switch (esr >> 26 & 0x3F) {
        case 0x00: f.kind = Fault::Illegal; f.name = "undefined instruction"; f.addr = 0; break;
        case 0x20: case 0x21: f.kind = Fault::Exec; f.name = "instruction abort"; break;
        case 0x24: case 0x25: f.kind = esr & 1 << 6 ? Fault::Write : Fault::Read; f.name = "data abort"; break;
        }
    trap_fault(*c, f);
}

void zeton::arch::ctx_print(const Context& c) {
    static const char* const n[] = {"x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
                                    "x16", "x17", "x18", "x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28", "fp", "lr"};
    for (int i = 0; i < 31; ++i) klog::reg(i, n[i], c.x[i]);
    klog::reg(31, "sp", c.sp);
    klog::reg(32, "pc", c.elr);
    klog::reg(33, "spsr", c.spsr);
    klog::puts("\n");
}
