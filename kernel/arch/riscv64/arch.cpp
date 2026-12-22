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

void early_console_remap(void* regs) { UART = static_cast<volatile uint8_t*>(regs); }
void cpu_init() { asm volatile("csrc sstatus, %0" ::"r"(1ul << 18)); } // SUM = 0：核心不能碰使用者頁；stvec 在 entry.S 設好
void drop_low_mappings(uint64_t) {}
void tlb_sync_new() { asm volatile("sfence.vma" ::: "memory"); } // RISC-V 允許快取「不存在」的項目

void cpu_relax() { asm volatile("nop"); }

[[noreturn]] void halt_forever() {
    for (;;) asm volatile("wfi");
}

} // namespace zeton::arch

extern "C" [[noreturn]] void zeton_arch_exception(uint64_t cause, uint64_t pc, uint64_t tval) {
    using zeton::Fault;
    switch (cause) {
    case 1: case 12: zeton::fatal_trap(Fault::Exec, "instruction fault", cause, pc, tval);
    case 5: case 13: zeton::fatal_trap(Fault::Read, "load fault", cause, pc, tval);
    case 7: case 15: zeton::fatal_trap(Fault::Write, "store fault", cause, pc, tval);
    case 2: zeton::fatal_trap(Fault::Illegal, "illegal instruction", cause, pc, tval);
    }
    zeton::fatal_trap(Fault::Other, "exception", cause, pc, tval);
}
