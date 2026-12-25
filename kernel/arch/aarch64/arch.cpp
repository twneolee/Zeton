// Zeton — aarch64 架構實作：PL011 UART（位址由 BootInfo.platform 給）
#include <zeton/ipc.h>
#include <zeton/arch.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>
#include <zeton/thread.h>
#include <zeton/trap.h>

void zeton_arch_irq(); // irq.cpp
extern "C" char zeton_empty_table[];
extern "C" void zeton_set_trap_frame(zeton::arch::Context*);
extern "C" void zeton_arch_drop_low(uint64_t delta);

namespace {

volatile uint32_t* UART = reinterpret_cast<volatile uint32_t*>(0x09000000);
constexpr int DR = 0x00 / 4, FR = 0x18 / 4, IBRD = 0x24 / 4, FBRD = 0x28 / 4, LCRH = 0x2c / 4, CR = 0x30 / 4, IMSC = 0x38 / 4, ICR = 0x44 / 4;
bool g_asid16 = false;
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

// MDSCR_EL1.SS 是整顆 CPU 的：開著時，SPSR.SS = 0 的執行緒一回去就會故障，所以只在換到單步的那條時才開
void step_mode(bool on) {
    uint64_t v;
    asm volatile("mrs %0, mdscr_el1" : "=r"(v));
    asm volatile("msr mdscr_el1, %0\n isb" ::"r"(on ? v | 1 : v & ~1ul));
}
bool early_console_direct() { return UART != 0; }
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
void cpu_init() { // VBAR、SCTLR 在 entry.S 設好
    uint64_t v;
    asm volatile("msr cpacr_el1, xzr\n msr cntkctl_el1, %0" ::"r"(2ul)); // 碰浮點就故障；EL0 可以讀虛擬計數器
    asm volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(v));
    g_asid16 = (v >> 4 & 0xF) == 2;
    if (g_asid16) {
        asm volatile("mrs %0, tcr_el1" : "=r"(v));
        asm volatile("msr tcr_el1, %0" ::"r"(v | 1ul << 36));
    }
    asm volatile("mrs %0, id_aa64mmfr1_el1" : "=r"(v));
    if (v >> 20 & 0xF) { // PAN：核心碰使用者的頁會故障。SPAN = 0：進核心時自動打開
        asm volatile("mrs %0, sctlr_el1" : "=r"(v));
        asm volatile("msr sctlr_el1, %0" ::"r"(v & ~(1ul << 23)));
        asm volatile(".inst 0xD500419F"); // msr pan, #1
    }
    asm volatile("isb");
}

unsigned asid_bits() { return g_asid16 ? 16 : 0; }
// 位址空間編號就是 ASID。只有 8 位元 ASID 的 CPU：編號會撞，切換時整個清掉
void activate_aspace(uint64_t root_pa, uint32_t id) {
    uint64_t root = root_pa ? root_pa : mm::v2p(zeton_empty_table);
    asm volatile("dsb ishst\n msr ttbr0_el1, %0\n isb" ::"r"(root | uint64_t(g_asid16 ? id : 0) << 48));
    if (!g_asid16) asm volatile("tlbi vmalle1\n dsb nsh\n isb");
}
void tlb_flush_page(uint32_t id, uint64_t va, bool) {
    if (!g_asid16) id = 0;
    asm volatile("dsb ishst\n tlbi vae1is, %0\n dsb ish\n isb" ::"r"(uint64_t(id) << 48 | (va >> 12 & 0xFFFFFFFFFFFul)));
}
void tlb_flush_aspace(uint32_t id, bool) {
    if (!g_asid16) id = 0;
    asm volatile("dsb ishst\n tlbi aside1is, %0\n dsb ish\n isb" ::"r"(uint64_t(id) << 48));
}
// ★ 模擬器和 QEMU TCG 沒有真的 cache：漏了也測不出來
void sync_icache(const void* p, uint64_t size) {
    uint64_t ctr, a = reinterpret_cast<uint64_t>(p), end = a + size;
    asm volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint64_t d = 4ul << (ctr >> 16 & 15), i = 4ul << (ctr & 15);
    for (uint64_t x = a & ~(d - 1); x < end; x += d) asm volatile("dc cvau, %0" ::"r"(x));
    asm volatile("dsb ish");
    // 指令快取可能用虛擬位址當索引（VIPT），使用者會從另一個位址執行：那種就整個清掉
    if ((ctr >> 14 & 3) == 3) for (uint64_t x = a & ~(i - 1); x < end; x += i) asm volatile("ic ivau, %0" ::"r"(x));
    else asm volatile("ic ialluis");
    asm volatile("dsb ish\n isb");
}
uint32_t port_in(uint16_t, unsigned) { return 0; }
void port_out(uint16_t, unsigned, uint32_t) {}
void drop_low_mappings(uint64_t delta) { zeton_arch_drop_low(delta); }
void tlb_sync_new() { asm volatile("dsb ishst\n isb"); }

void set_trap_frame(Context* c) { zeton_set_trap_frame(c); }

void cpu_relax() { asm volatile("yield"); }

void reboot() { // PSCI SYSTEM_RESET，走 HVC。韌體要的是 SMC 時會變成未定義指令：停機途中再出錯就只是停住
    register uint64_t x0 asm("x0") = 0x84000009;
    asm volatile("hvc #0" : "+r"(x0)::"x1", "x2", "x3", "memory");
}

void irq_stop(); // irq.cpp
[[noreturn]] void halt_forever() {
    irq_stop(); // 不然還在等的中斷會讓 wfi 馬上醒，停住了卻一直空轉
    for (;;) asm volatile("wfi");
}

} // namespace zeton::arch

// entry.S 的向量表呼叫；kind 的意思見那裡
static_assert(sizeof(zeton::arch::Context) == 272); // entry.S 寫死的
[[gnu::noinline]] static void handle(zeton::arch::Context* c, uint64_t kind, uint64_t esr, uint64_t far) {
    using namespace zeton;
    if ((kind & ~8ul) == 1) { // 從核心或使用者模式來的 IRQ
        zeton_arch_irq();
        return trap::leaving();
    }
    static const char* const names[] = {"sync exception", "unexpected IRQ", "FIQ", "SError"};
    FaultInfo f{Fault::Other, (kind & 7) != 0, names[kind & 3], esr, far};
    if ((kind & 3) == 0) switch (esr >> 26 & 0x3F) {
        case 0x18: f.kind = Fault::Illegal; f.name = "system register access"; f.addr = 0; break;
        case 0x00: f.kind = Fault::Illegal; f.name = "undefined instruction"; f.addr = 0; break;
        case 0x07: f.kind = Fault::Fpu; f.name = "FP/SIMD access"; f.addr = 0; break;
        case 0x22: f.kind = Fault::Arith; f.name = "pc alignment"; break;
        case 0x26: f.kind = Fault::Arith; f.name = "sp alignment"; break;
        case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x3C: f.kind = Fault::Break; f.name = "breakpoint"; f.addr = 0; break;
        case 0x20: case 0x21: f.kind = Fault::Exec; f.name = "instruction abort"; break;
        case 0x24: case 0x25: f.kind = esr & 1 << 6 ? Fault::Write : Fault::Read; f.name = "data abort"; break;
        }
    trap::fault(*c, f);
}

extern "C" zeton::arch::Context* zeton_arch_trap(zeton::arch::Context* c, uint64_t kind, uint64_t esr, uint64_t far) {
    if (kind == 8 && (esr >> 26 & 0x3F) == 0x15) return zeton::ipc::enter(*c); // SVC；ELR 已經指到下一條
    handle(c, kind, esr, far);
    return &zeton::g_root.current->ctx;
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
