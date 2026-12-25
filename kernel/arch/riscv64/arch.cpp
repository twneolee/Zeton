// Zeton — riscv64 架構實作：16550 UART（MMIO，位址由 BootInfo.platform 給）；韌體表格沒寫 UART 時經 SBI 輸出
#include <zeton/ipc.h>
#include <zeton/arch.h>
#include <zeton/klog.h>
#include <zeton/paging.h>
#include <zeton/root.h>
#include <zeton/thread.h>
#include <zeton/trap.h>

void zeton_arch_irq(uint64_t cause); // irq.cpp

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

void step_mode(bool) {} // 單步的開關全在暫存器現場裡
bool early_console_direct() { return UART != 0; }
void early_console_putc(char c) {
    if (c == '\n') early_console_putc('\r');
    if (g_sbi) { sbi_putchar(c); return; }
    if (!UART) return;
    while ((UART[5] & 0x20) == 0) cpu_relax();
    UART[0] = uint8_t(c);
}

void early_console_rx_irq() {
    if (!UART) return;
    UART[4] = 0x0B; // OUT2：有些晶片要它才送中斷
    UART[1] = 0x01;
}
int early_console_getc() { return UART && (UART[5] & 1) ? UART[0] : -1; }
void early_console_remap(void* regs) { UART = static_cast<volatile uint8_t*>(regs); }
static unsigned g_asid_bits;
static uint64_t satp() { uint64_t v; asm volatile("csrr %0, satp" : "=r"(v)); return v; }
void cpu_init() { // stvec 在 entry.S 設好
    asm volatile("csrc sstatus, %0" ::"r"(1ul << 18 | 3ul << 13)); // SUM = 0：核心不能碰使用者頁；FS = 0：碰浮點就是非法指令
    asm volatile("csrw scounteren, %0" ::"r"(2ul)); // 使用者可以讀 time
    uint64_t was, got; // ASID 有幾個位元：全部寫 1，讀回來看留下幾個
    asm volatile("csrr %0, satp\n csrw satp, %2\n csrr %1, satp\n csrw satp, %0\n sfence.vma" : "=&r"(was), "=&r"(got) : "r"(satp() | 0xFFFFull << 44) : "memory");
    unsigned bits = 0;
    for (uint64_t v = got >> 44 & 0xFFFF; v & 1; v >>= 1) ++bits;
    g_asid_bits = bits >= 10 ? bits : 0;
}

// 位址空間編號就是 ASID。寬度由硬體決定（可以是 0）：不到 10 位元就不用，換 satp 時清掉所有非 Global 的項目
unsigned asid_bits() { return g_asid_bits; }
void activate_aspace(uint64_t root_pa, uint32_t id) {
    if (!root_pa) root_pa = g_root.page_root;
    if (g_asid_bits) { // 改頁表的人已經照編號清過了，這裡不用再清
        asm volatile("csrw satp, %0" ::"r"(kSatpSv39 | uint64_t(id) << 44 | root_pa >> 12) : "memory");
        return;
    }
    asm volatile("sfence.vma\n csrw satp, %0\n sfence.vma x0, %1" ::"r"(kSatpSv39 | root_pa >> 12), "r"(0ul) : "memory");
}
void tlb_flush_page(uint32_t id, uint64_t va, bool active) {
    if (g_asid_bits) asm volatile("sfence.vma %0, %1" ::"r"(va), "r"(uint64_t(id)) : "memory");
    else if (active) asm volatile("sfence.vma %0" ::"r"(va) : "memory");
}
void tlb_flush_aspace(uint32_t id, bool active) {
    if (g_asid_bits) asm volatile("sfence.vma x0, %0" ::"r"(uint64_t(id)) : "memory");
    else if (active) asm volatile("sfence.vma x0, %0" ::"r"(0ul) : "memory");
}
void sync_icache(const void*, uint64_t) { asm volatile("fence.i" ::: "memory"); }
uint32_t port_in(uint16_t, unsigned) { return 0; }
void port_out(uint16_t, unsigned, uint32_t) {}
void drop_low_mappings(uint64_t) {}
void tlb_sync_new() { asm volatile("sfence.vma" ::: "memory"); } // RISC-V 允許快取「不存在」的項目

void set_trap_frame(Context* c) { asm volatile("csrw sscratch, %0" ::"r"(c + 1)); }

void cpu_relax() { asm volatile("nop"); }

void reboot() { // SBI System Reset：warm reboot
    register long a0 asm("a0") = 2;
    register long a1 asm("a1") = 0;
    register long a6 asm("a6") = 0;
    register long a7 asm("a7") = 0x53525354;
    asm volatile("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
}

[[noreturn]] void halt_forever() {
    asm volatile("csrw sie, zero"); // 不然還在等的中斷會讓 wfi 馬上醒，停住了卻一直空轉
    for (;;) asm volatile("wfi");
}

} // namespace zeton::arch

static_assert(sizeof(zeton::arch::Context) == 272); // entry.S 寫死的
[[gnu::noinline]] static void handle(zeton::arch::Context* c, uint64_t cause, uint64_t tval) {
    using namespace zeton;
    if (cause >> 63) {
        zeton_arch_irq(cause & 0xFF);
        return trap::leaving();
    }
    FaultInfo f{Fault::Other, false, "exception", cause, tval};
    switch (cause) {
    case 1: case 12: f.kind = Fault::Exec; f.name = "instruction fault"; break;
    case 2: f.kind = Fault::Illegal; f.name = "illegal instruction"; break;
    case 3: f.kind = Fault::Break; f.name = "breakpoint"; break;
    case 0: case 4: case 6: f.kind = Fault::Arith; f.name = "misaligned"; break;
    case 5: case 13: f.kind = Fault::Read; f.name = "load fault"; break;
    case 7: case 15: f.kind = Fault::Write; f.name = "store fault"; break;
    }
    trap::fault(*c, f);
}

extern "C" zeton::arch::Context* zeton_arch_trap(zeton::arch::Context* c, uint64_t cause, uint64_t tval) {
    if (cause == 8) { // 使用者的 ecall
        c->pc += 4;
        return zeton::ipc::enter(*c);
    }
    handle(c, cause, tval);
    return &zeton::g_root.current->ctx;
}

void zeton::arch::ctx_print(const Context& c) {
    static const char* const n[] = {"pc", "ra", "sp", "gp", "tp", "t0", "t1", "t2", "s0", "s1", "a0", "a1", "a2", "a3", "a4", "a5",
                                    "a6", "a7", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11", "t3", "t4", "t5", "t6"};
    klog::reg(0, n[0], c.pc);
    for (int i = 1; i < 32; ++i) klog::reg(i, n[i], c.x[i]);
    klog::reg(32, "sst", c.sstatus);
    klog::puts("\n");
}
