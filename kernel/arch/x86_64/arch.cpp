// Zeton — x86_64 架構實作：COM1 序列埠早期主控台
#include <zeton/arch.h>

namespace {

inline void outb(uint16_t port, uint8_t v) { asm volatile("outb %0, %1" ::"a"(v), "Nd"(port)); }
inline uint8_t inb(uint16_t port) {
    uint8_t v;
    asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

uint16_t COM1 = 0x3F8;

} // namespace

namespace zeton::arch {

void early_console_init(const PlatformInfo* p) {
    if (p) COM1 = p->console == ConsoleKind::Pc16550 ? uint16_t(p->console_base) : 0;
    if (!COM1) return;
    outb(COM1 + 1, 0x00); // 關中斷
    outb(COM1 + 3, 0x80); // DLAB
    outb(COM1 + 0, 0x01); // 115200 baud
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03); // 8N1
    outb(COM1 + 2, 0xC7); // FIFO
    outb(COM1 + 4, 0x0B);
}

void early_console_putc(char c) {
    if (!COM1) return;
    if (c == '\n') early_console_putc('\r');
    while ((inb(COM1 + 5) & 0x20) == 0) cpu_relax();
    outb(COM1, uint8_t(c));
}

void cpu_relax() { asm volatile("pause"); }

[[noreturn]] void halt_forever() {
    for (;;) asm volatile("cli; hlt");
}

} // namespace zeton::arch
