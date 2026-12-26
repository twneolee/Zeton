// Zeton — x86_64 中斷與計時器：Local APIC（xAPIC 或 x2APIC）、I/O APIC、TSC
// 向量：0x30 起 = GSI 0 起、0xF0 = 計時器、0xFF = 假中斷。8259 全部遮住
#include <zeton/arch.h>
#include <zeton/mm.h>
#include <zeton/trap.h>

namespace {
constexpr uint32_t kGsiBase = 0x30, kTimerVec = 0xF0, kSpurious = 0xFF, kMaxGsi = kTimerVec - kGsiBase;
constexpr uint32_t LAPIC_ID = 0x20, TPR = 0x80, EOI = 0xB0, SVR = 0xF0, LVT_TIMER = 0x320, LVT_LINT0 = 0x350, LVT_LINT1 = 0x360,
                   TIMER_INIT = 0x380, TIMER_CUR = 0x390, TIMER_DIV = 0x3E0;

// 硬體的位置：從 BootInfo 就能重新算出來，所以不放 KernelRoot
volatile uint32_t* g_lapic = nullptr; // nullptr = x2APIC（走 MSR）
volatile uint32_t* g_ioapic = nullptr;
uint32_t g_gsis = 0;
uint64_t g_tsc_hz = 0, g_apic_hz = 0;

uint64_t rdmsr(uint32_t n) { uint32_t l, h; asm volatile("rdmsr" : "=a"(l), "=d"(h) : "c"(n)); return uint64_t(h) << 32 | l; }
void wrmsr(uint32_t n, uint64_t v) { asm volatile("wrmsr" ::"c"(n), "a"(uint32_t(v)), "d"(uint32_t(v >> 32))); }
void outb(uint16_t port, uint8_t v) { asm volatile("outb %0, %1" ::"a"(v), "Nd"(port)); }

uint32_t lapic_rd(uint32_t r) { return g_lapic ? g_lapic[r / 4] : uint32_t(rdmsr(0x800 + r / 16)); }
void lapic_wr(uint32_t r, uint32_t v) { if (g_lapic) g_lapic[r / 4] = v; else wrmsr(0x800 + r / 16, v); }
uint32_t io_rd(uint32_t r) { g_ioapic[0] = r; return g_ioapic[4]; }
void io_wr(uint32_t r, uint32_t v) { g_ioapic[0] = r; g_ioapic[4] = v; }
} // namespace

namespace zeton::arch {

uint64_t now() { uint32_t l, h; asm volatile("rdtsc" : "=a"(l), "=d"(h)); return uint64_t(h) << 32 | l; }

uint64_t irq_end() { return 0; }
const char* irq_name() { return g_lapic ? "APIC" : "x2APIC"; }

const char* irq_init(const PlatformInfo& p) {
    if (p.irqchip != IrqChip::Apic) return "no APIC";
    if (!p.clock_hz) return "TSC frequency unknown";
    outb(0x21, 0xFF); // 8259：全部遮住
    outb(0xA1, 0xFF);

    uint64_t base = rdmsr(0x1B);
    if (!(base & 1 << 11)) wrmsr(0x1B, base |= 1 << 11);
    if (!(base & 1 << 10)) {
        g_lapic = static_cast<volatile uint32_t*>(mm::map_mmio(p.irqchip_base[0], 0x1000));
        if (!g_lapic) return "cannot map the local APIC";
    }
    g_ioapic = static_cast<volatile uint32_t*>(mm::map_mmio(p.irqchip_base[1], 0x20));
    if (!g_ioapic) return "cannot map the I/O APIC";
    g_gsis = (io_rd(1) >> 16 & 0xFF) + 1;
    if (g_gsis > kMaxGsi) g_gsis = kMaxGsi;
    for (uint32_t i = 0; i < g_gsis; ++i) irq_mask(i);

    lapic_wr(SVR, 0x100 | kSpurious);
    lapic_wr(TPR, 0);
    lapic_wr(LVT_LINT0, 1 << 16); // 8259 接在這裡
    lapic_wr(LVT_LINT1, 4 << 8);  // NMI
    // 量 APIC 計時器：除以 16，跑 5 ms 的 TSC
    g_tsc_hz = p.clock_hz;
    lapic_wr(TIMER_DIV, 3);
    lapic_wr(LVT_TIMER, 1 << 16 | kTimerVec);
    uint64_t t0 = now(), want = g_tsc_hz / 200, t1;
    lapic_wr(TIMER_INIT, 0xFFFFFFFF);
    do t1 = now(); while (t1 - t0 < want);
    uint32_t used = 0xFFFFFFFF - lapic_rd(TIMER_CUR);
    lapic_wr(TIMER_INIT, 0);
    g_apic_hz = uint64_t(used) * 200;
    if (!used) return "local APIC timer does not count";
    lapic_wr(LVT_TIMER, kTimerVec); // 一次性、不遮
    return nullptr;
}

void irq_mask(uint32_t gsi) {
    if (gsi < g_gsis) io_wr(0x10 + 2 * gsi, 1 << 16);
}
void irq_unmask(uint32_t gsi) {
    if (gsi >= g_gsis) return;
    uint32_t id = g_lapic ? lapic_rd(LAPIC_ID) >> 24 : lapic_rd(LAPIC_ID);
    io_wr(0x11 + 2 * gsi, id << 24);
    io_wr(0x10 + 2 * gsi, (kGsiBase + gsi) | (gsi >= 16 ? 0xA000 : 0)); // ISA（0–15）：上緣、高態；PCI：電位、低態
}

bool irq_usable(uint32_t gsi) { return gsi < g_gsis; }
// I/O APIC 沒用到的向量給 MSI：裝置直接寫 local APIC，沒有線可以遮（irq_mask 什麼都不做），每次都是上緣觸發
bool msi_message(uint32_t n, uint64_t& addr, uint32_t& data) {
    if (n < g_gsis || n >= kMaxGsi) return false;
    const uint32_t id = g_lapic ? lapic_rd(LAPIC_ID) >> 24 : lapic_rd(LAPIC_ID);
    if (id > 0xFF) return false; // 要中斷重新對映才寫得下
    addr = 0xFEE00000 | id << 12;
    data = kGsiBase + n;
    return true;
}

void irq_enable() { asm volatile("sti"); }
void irq_disable() { asm volatile("cli"); }
bool irq_save() { uint64_t f; asm volatile("pushfq\n popq %0\n cli" : "=r"(f)); return f & 1 << 9; }
void wait_for_interrupt() { asm volatile("sti; hlt; cli"); } // sti 之後的一條指令執行完才會收中斷，不會漏

void set_alarm(uint64_t deadline) {
    uint64_t t = now(), d = deadline > t ? deadline - t : 0;
    uint64_t max = 10 * g_tsc_hz; // 太遠就先睡 10 秒，醒來的人會再設
    if (d > max) d = max;
    uint64_t n = d * (g_apic_hz / 1000 + 1) / (g_tsc_hz / 1000 + 1) + 1;
    lapic_wr(TIMER_INIT, n > 0xFFFFFFFF ? 0xFFFFFFFF : uint32_t(n));
}

} // namespace zeton::arch

void zeton_arch_irq(uint32_t vector) {
    using namespace zeton;
    if (vector == kSpurious) return trap::spurious(); // 假中斷不能送 EOI
    if (vector == kTimerVec) trap::timer();
    else {
        trap::irq(vector >= kGsiBase && vector < kTimerVec ? vector - kGsiBase : kStrayIrq); // 沒有對應的線：韌體留下來、還沒送出的
        trap::irq_done();
    }
    lapic_wr(EOI, 0);
}
