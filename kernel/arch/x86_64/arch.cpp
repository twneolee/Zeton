// Zeton — x86_64 架構實作：COM1 序列埠早期主控台
#include <zeton/arch.h>
#include <zeton/klog.h>
#include <zeton/trap.h>

extern "C" char zeton_isr_table[], trap_stack_top[], nmi_stack_top[];
void zeton_arch_irq(uint32_t vector); // irq.cpp
extern "C" uint64_t zeton_gdt[];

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

void early_console_rx_irq() { if (COM1) outb(COM1 + 1, 0x01); } // MCR 的 OUT2 在 init 已開
int early_console_getc() { return COM1 && (inb(COM1 + 5) & 1) ? inb(COM1) : -1; }
void early_console_remap(void*) {} // I/O port，和頁表無關
void drop_low_mappings(uint64_t) {}
void tlb_sync_new() {}             // x86：從不存在變成存在不用清

namespace {
void cpuid(uint32_t leaf, uint32_t sub, uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub));
}
uint64_t rdmsr(uint32_t n) { uint32_t l, h; asm volatile("rdmsr" : "=a"(l), "=d"(h) : "c"(n)); return uint64_t(h) << 32 | l; }
void wrmsr(uint32_t n, uint64_t v) { asm volatile("wrmsr" ::"c"(n), "a"(uint32_t(v)), "d"(uint32_t(v >> 32))); }

struct __attribute__((packed)) Gate { uint16_t lo, sel; uint8_t ist, type; uint16_t mid; uint32_t hi, zero; };
struct __attribute__((packed)) Tss { uint32_t _0; uint64_t rsp[3]; uint64_t _1; uint64_t ist[7]; uint64_t _2; uint16_t _3, iomap; };
struct __attribute__((packed)) DescPtr { uint16_t limit; uint64_t base; };
alignas(16) Gate g_idt[256];
alignas(16) Tss g_tss;
} // namespace

void cpu_init() {
    for (int i = 0; i < 256; ++i) { // 0–31 例外，其餘是硬體中斷（irq.cpp）
        uint64_t f = reinterpret_cast<uint64_t>(zeton_isr_table) + uint64_t(i) * 16;
        g_idt[i] = {uint16_t(f), 0x08, uint8_t(i == 2 || i == 8 || i == 18 ? 2 : 1), 0x8E, uint16_t(f >> 16), uint32_t(f >> 32), 0};
    }
    DescPtr idt{sizeof(g_idt) - 1, reinterpret_cast<uint64_t>(g_idt)};
    asm volatile("lidt %0" ::"m"(idt));
    g_tss.ist[0] = reinterpret_cast<uint64_t>(trap_stack_top);
    g_tss.ist[1] = reinterpret_cast<uint64_t>(nmi_stack_top);
    g_tss.iomap = sizeof(Tss);
    uint64_t t = reinterpret_cast<uint64_t>(&g_tss), lim = sizeof(Tss) - 1;
    zeton_gdt[3] = lim | (t & 0xFFFFFF) << 16 | 0x89ull << 40 | (t >> 24 & 0xFF) << 56;
    zeton_gdt[4] = t >> 32;
    asm volatile("ltr %w0" ::"r"(0x18));

    uint32_t a, b, c, d, max;
    cpuid(0, 0, max, b, c, d);
    wrmsr(0xC0000080, rdmsr(0xC0000080) | 1u << 11);  // EFER.NXE
    uint64_t cr;
    asm volatile("mov %%cr0, %0" : "=r"(cr));
    asm volatile("mov %0, %%cr0" ::"r"(cr | 1u << 16)); // WP：核心也不能寫唯讀頁
    cpuid(1, 0, a, b, c, d);
    if (d & 1u << 16) wrmsr(0x277, (rdmsr(0x277) & ~0xFF00ull) | 0x0100); // PAT 第 1 項 = WC（framebuffer）
    if (max >= 7) {
        cpuid(7, 0, a, b, c, d);
        asm volatile("mov %%cr4, %0" : "=r"(cr));
        if (b & 1u << 7) cr |= 1u << 20;   // SMEP
        if (b & 1u << 20) cr |= 1u << 21;  // SMAP
        asm volatile("mov %0, %%cr4" ::"r"(cr));
    }
}

void cpu_relax() { asm volatile("pause"); }

[[noreturn]] void halt_forever() {
    for (;;) asm volatile("cli; hlt");
}

} // namespace zeton::arch

extern "C" void zeton_arch_trap(zeton::arch::Context* c) {
    using namespace zeton;
    if (c->vector >= 32) return zeton_arch_irq(uint32_t(c->vector));
    FaultInfo f{Fault::Other, false, "exception", c->vector << 32 | c->error, 0};
    switch (c->vector) {
    case 0: f.name = "#DE"; break;
    case 2: f.name = "NMI"; f.fatal = true; break;
    case 6: f.name = "#UD"; f.kind = Fault::Illegal; break;
    case 8: f.name = "#DF"; f.fatal = true; break;
    case 13: f.name = "#GP"; break;
    case 14:
        f.name = "#PF";
        f.code = c->error;
        f.kind = c->error & 16 ? Fault::Exec : c->error & 2 ? Fault::Write : Fault::Read;
        asm volatile("mov %%cr2, %0" : "=r"(f.addr));
        break;
    case 18: f.name = "#MC"; f.fatal = true; break;
    }
    trap_fault(*c, f);
}

void zeton::arch::ctx_print(const Context& c) {
    static const char* const n[] = {"r15", "r14", "r13", "r12", "r11", "r10", "r9", "r8", "rbp", "rdi", "rsi", "rdx", "rcx", "rbx", "rax"};
    auto* r = reinterpret_cast<const uint64_t*>(&c);
    for (int i = 0; i < 15; ++i) klog::reg(i, n[i], r[i]);
    klog::reg(15, "rsp", c.rsp);
    klog::reg(16, "rip", c.rip);
    klog::reg(17, "flags", c.rflags);
    klog::puts("\n");
}
