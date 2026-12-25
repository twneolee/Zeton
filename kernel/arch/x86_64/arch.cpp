// Zeton — x86_64 架構實作：COM1 序列埠早期主控台
#include <zeton/ipc.h>
#include <zeton/arch.h>
#include <zeton/arch_pcid.h>
#include <zeton/klog.h>
#include <zeton/root.h>
#include <zeton/thread.h>
#include <zeton/trap.h>

extern "C" char zeton_isr_table[], trap_stack_top[], nmi_stack_top[];
void zeton_arch_irq(uint32_t vector); // irq.cpp
extern "C" uint64_t zeton_gdt[];
extern "C" void zeton_syscall_entry();

namespace {

inline void outb(uint16_t port, uint8_t v) { asm volatile("outb %0, %1" ::"a"(v), "Nd"(port)); }
inline uint8_t inb(uint16_t port) {
    uint8_t v;
    asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

uint16_t COM1 = 0x3F8;
bool tx_empty() { // 一個字 87 微秒；最多等約 0.2 秒（一次 inb 約 1 微秒）
    for (uint32_t i = 0; i < 200000; ++i) {
        const uint8_t s = inb(COM1 + 5);
        if (s != 0xFF && s & 0x20) return true;
        asm volatile("pause");
    }
    return false;
}

} // namespace

namespace zeton::arch {

void early_console_init(const PlatformInfo* p) {
    if (p) COM1 = p->console == ConsoleKind::Pc16550 ? uint16_t(p->console_base) : 0;
    if (!COM1) return;
    // 很多 PC 沒有序列埠：讀出來全是 0xFF，看起來像「永遠有字可以讀」。暫存器寫得進去才算有
    outb(COM1 + 7, 0x5A);
    bool there = inb(COM1 + 7) == 0x5A;
    outb(COM1 + 7, 0xA5);
    if (!there || inb(COM1 + 7) != 0xA5) { COM1 = 0; return; }
    outb(COM1 + 1, 0x00); // 關中斷
    outb(COM1 + 3, 0x80); // DLAB
    outb(COM1 + 0, 0x01); // 115200 baud
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03); // 8N1
    outb(COM1 + 2, 0xC7); // FIFO
    outb(COM1 + 4, 0x0B);
    // 筆電的 EC 可能只接了暫存器、後面沒有東西：傳送永遠不會變空。等不到就當作沒有
    if (!tx_empty()) COM1 = 0;
}

void step_mode(bool) {} // 單步的開關全在暫存器現場裡
bool early_console_direct() { return COM1 != 0; }
void early_console_putc(char c) {
    if (!COM1) return;
    if (c == '\n') early_console_putc('\r');
    if (!tx_empty()) { COM1 = 0; return; } // 送到一半壞掉：不要陪它卡住
    outb(COM1, uint8_t(c));
}

void early_console_rx_irq() { if (COM1) outb(COM1 + 1, 0x01); } // MCR 的 OUT2 在 init 已開
int early_console_getc() { return COM1 && (inb(COM1 + 5) & 1) ? inb(COM1) : -1; }
void sync_icache(const void*, uint64_t) {} // x86 的指令快取自己會跟上

static Pcid g_pcid;
unsigned asid_bits() { return g_pcid.on ? 12 : 0; }
void activate_aspace(uint64_t root_pa, uint32_t id) {
    asm volatile("mov %0, %%cr3" ::"r"(g_pcid.cr3(root_pa ? root_pa : g_root.page_root, id)) : "memory");
}
// 有些 CPU（Alder Lake 等）開了 PCID 後，INVLPG 清不掉 Global 的項目。這裡只清使用者的頁，它們都不是 Global
void tlb_flush_page(uint32_t id, uint64_t va, bool active) {
    if (active) asm volatile("invlpg (%0)" ::"r"(va) : "memory");
    else g_pcid.defer(id);
}
void tlb_flush_aspace(uint32_t id, bool active) {
    if (!active) return g_pcid.defer(id);
    uint64_t v; // 讀出來的 bit 63 是 0：寫回去就會清掉目前這個編號
    asm volatile("mov %%cr3, %0\n mov %0, %%cr3" : "=r"(v)::"memory");
}
uint32_t port_in(uint16_t port, unsigned width) {
    uint32_t v = 0;
    if (width == 1) v = inb(port);
    else if (width == 2) { uint16_t w; asm volatile("inw %1, %0" : "=a"(w) : "Nd"(port)); v = w; }
    else asm volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
void port_out(uint16_t port, unsigned width, uint32_t v) {
    if (width == 1) outb(port, uint8_t(v));
    else if (width == 2) asm volatile("outw %w0, %1" ::"a"(v), "Nd"(port));
    else asm volatile("outl %0, %1" ::"a"(v), "Nd"(port));
}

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
static_assert(__builtin_offsetof(Tss, ist) == 36 && sizeof(Context) == 176); // entry.S 寫死的
} // namespace
extern "C" { alignas(16) Tss zeton_tss; }

void cpu_init() {
    for (int i = 0; i < 256; ++i) { // 0–31 例外，其餘是硬體中斷（irq.cpp）
        uint64_t f = reinterpret_cast<uint64_t>(zeton_isr_table) + uint64_t(i) * 16;
        g_idt[i] = {uint16_t(f), 0x08, uint8_t(i == 2 || i == 8 || i == 18 ? 2 : 1), 0x8E, uint16_t(f >> 16), uint32_t(f >> 32), 0};
    }
    g_idt[3].type = 0xEE; // int3：使用者可以用
    DescPtr idt{sizeof(g_idt) - 1, reinterpret_cast<uint64_t>(g_idt)};
    asm volatile("lidt %0" ::"m"(idt));
    zeton_tss.ist[0] = reinterpret_cast<uint64_t>(trap_stack_top);
    zeton_tss.ist[1] = reinterpret_cast<uint64_t>(nmi_stack_top);
    zeton_tss.iomap = sizeof(Tss);
    uint64_t t = reinterpret_cast<uint64_t>(&zeton_tss), lim = sizeof(Tss) - 1;
    zeton_gdt[3] = lim | (t & 0xFFFFFF) << 16 | 0x89ull << 40 | (t >> 24 & 0xFF) << 56;
    zeton_gdt[4] = t >> 32;
    asm volatile("ltr %w0" ::"r"(0x18));

    uint32_t a, b, c, d, max;
    cpuid(0, 0, max, b, c, d);
    wrmsr(0xC0000080, rdmsr(0xC0000080) | 1u << 11 | 1); // EFER.NXE、SCE
    // SYSCALL：CS／SS = 0x08／0x10；進來時關中斷，並清掉 TF、DF、NT、AC
    wrmsr(0xC0000081, uint64_t(0x20) << 48 | uint64_t(0x08) << 32);
    wrmsr(0xC0000082, reinterpret_cast<uint64_t>(&zeton_syscall_entry));
    wrmsr(0xC0000084, 1 << 8 | 1 << 9 | 1 << 10 | 1 << 14 | 1 << 18);
    wrmsr(0xC0000100, 0); // FS、GS base：韌體留下的
    wrmsr(0xC0000101, 0);
    uint64_t cr;
    asm volatile("mov %%cr0, %0" : "=r"(cr));
    // WP：核心也不能寫唯讀頁。TS、清掉 EM：碰浮點、SSE 就 #NM（還不替執行緒保存浮點暫存器）
    asm volatile("mov %0, %%cr0" ::"r"((cr | 1u << 16 | 1u << 3) & ~4ull));
    asm volatile("mov %%cr4, %0" : "=r"(cr));
    cr = (cr | 1u << 9) & ~(1ull << 16 | 1ull << 8); // OSFXSR；關 FSGSBASE（FS、GS base 還不跟著執行緒換）、PCE
    asm volatile("mov %0, %%cr4" ::"r"(cr));
    cpuid(1, 0, a, b, c, d);
    // PCID：這時 CR3 是暫時頁表，低 12 位元是 0（開的時候規定要是 0）
    if (c & 1u << 17) { cr |= 1u << 17; asm volatile("mov %0, %%cr4" ::"r"(cr)); g_pcid.on = true; }
    if (d & 1u << 16) wrmsr(0x277, (rdmsr(0x277) & ~0xFF00ull) | 0x0100); // PAT 第 1 項 = WC（framebuffer）
    if (max >= 7) {
        cpuid(7, 0, a, b, c, d);
        asm volatile("mov %%cr4, %0" : "=r"(cr));
        if (b & 1u << 7) cr |= 1u << 20;   // SMEP
        if (b & 1u << 20) cr |= 1u << 21;  // SMAP
        asm volatile("mov %0, %%cr4" ::"r"(cr));
    }
}

void set_trap_frame(Context* c) { zeton_tss.ist[0] = reinterpret_cast<uint64_t>(c + 1); }

void cpu_relax() { asm volatile("pause"); }

void reboot() {
    auto wait = [] { for (int i = 0; i < 100000; ++i) inb(0x80); }; // 每次約 1 微秒
    outb(0xCF9, 0x02); // 晶片組的重置暫存器：重置 CPU 和週邊，不切電源
    outb(0xCF9, 0x06);
    wait();
    outb(0x64, 0xFE);  // 鍵盤控制器
    wait();
    struct [[gnu::packed]] { uint16_t limit; uint64_t base; } none{0, 0}; // 沒有 IDT：下一個例外就重置
    asm volatile("lidt %0\n int3" ::"m"(none));
}

[[noreturn]] void halt_forever() {
    for (;;) asm volatile("cli; hlt");
}

} // namespace zeton::arch

[[gnu::noinline]] static void handle(zeton::arch::Context* c) {
    using namespace zeton;
    if (c->vector >= 32) {
        zeton_arch_irq(uint32_t(c->vector));
        return trap::leaving();
    }
    FaultInfo f{Fault::Other, false, "exception", c->vector << 32 | c->error, 0};
    switch (c->vector) {
    case 0: f.name = "#DE"; f.kind = Fault::Arith; break;
    case 1: f.name = "#DB"; f.kind = Fault::Break; break;
    case 3: f.name = "#BP"; f.kind = Fault::Break; break;
    case 7: f.name = "#NM"; f.kind = Fault::Fpu; break;
    case 17: f.name = "#AC"; f.kind = Fault::Arith; break;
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
    trap::fault(*c, f);
}

extern "C" zeton::arch::Context* zeton_arch_trap(zeton::arch::Context* c) {
    if (c->vector == 256) return zeton::ipc::enter(*c);
    handle(c);
    return &zeton::g_root.current->ctx;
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
