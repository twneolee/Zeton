// Zeton — aarch64 中斷與計時器：GICv2／GICv3、虛擬計時器（CNTV）
// GICv3 的 CPU 介面走系統暫存器，用 S3_… 編號寫，組譯器不必認得名稱
#include <zeton/arch.h>
#include <zeton/mm.h>
#include <zeton/trap.h>

namespace {
// 硬體的位置：從 BootInfo 就能重新算出來，所以不放 KernelRoot
volatile uint8_t* g_dist = nullptr;
volatile uint8_t* g_cpu = nullptr;  // GICv2：CPU 介面
volatile uint8_t* g_sgi = nullptr;  // GICv3：這顆 CPU 的 redistributor 裡管 0–31 的那一頁
uint32_t g_lines = 0, g_timer = 0;
uint64_t g_affinity = 0;
uint64_t g_cpus_end = 0;            // GICv3：每顆 CPU 的 redistributor 排到哪裡

volatile uint32_t& r32(volatile uint8_t* b, uint32_t off) { return *reinterpret_cast<volatile uint32_t*>(b + off); }
volatile uint64_t& r64(volatile uint8_t* b, uint32_t off) { return *reinterpret_cast<volatile uint64_t*>(b + off); }
constexpr uint32_t kDefaultPrio = 0xA0A0A0A0;

bool wait_clear(volatile uint8_t* b, uint32_t off, uint32_t bit) {
    for (int i = 0; i < 10000000; ++i)
        if (!(r32(b, off) & bit)) return true;
    return false;
}

const char* init_v3(uint64_t gicr) {
    uint64_t mpidr;
    asm volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    uint32_t aff = uint32_t(mpidr & 0xFFFFFF) | uint32_t(mpidr >> 32 & 0xFF) << 24;
    g_affinity = mpidr & 0xFF00FFFFFFull;
    volatile uint8_t* rd = nullptr;
    for (int i = 0; i < 256; ++i) { // 找自己的那一份；開機的 CPU 通常是第一份。看到最後一份為止：後面就不是中斷控制器了
        auto* f = static_cast<volatile uint8_t*>(zeton::mm::map_mmio(gicr, 0x20000));
        if (!f) return "cannot map the GIC redistributor";
        uint64_t typer = r64(f, 8);
        if (uint32_t(typer >> 32) == aff) rd = f;
        gicr += typer & 1 << 1 ? 0x40000 : 0x20000; // 有 VLPIS 的多兩頁
        g_cpus_end = gicr;
        if (typer & 1 << 4) break;                  // Last
    }
    if (!rd) return "no GIC redistributor for this CPU";
    r32(rd, 0x14) = r32(rd, 0x14) & ~2u; // GICR_WAKER.ProcessorSleep
    if (!wait_clear(rd, 0x14, 4)) return "GIC redistributor does not wake up";
    g_sgi = rd + 0x10000;
    r32(g_dist, 0) = 1 << 4 | 1 << 1; // ARE、EnableGrp1（非安全或單一安全狀態）
    if (!wait_clear(g_dist, 0, 1u << 31)) return "GIC distributor is stuck";
    r32(g_sgi, 0x180) = 0xFFFFFFFF;   // 0–31 先全關
    r32(g_sgi, 0x080) = 0xFFFFFFFF;   // 都是 group 1
    for (uint32_t i = 0; i < 32; i += 4) r32(g_sgi, 0x400 + i) = kDefaultPrio;
    for (uint32_t i = 32; i < g_lines; i += 32) r32(g_dist, 0x080 + i / 8) = 0xFFFFFFFF;

    uint64_t sre;
    asm volatile("mrs %0, S3_0_C12_C12_5" : "=r"(sre)); // ICC_SRE_EL1
    asm volatile("msr S3_0_C12_C12_5, %0\n isb" ::"r"(sre | 1));
    asm volatile("mrs %0, S3_0_C12_C12_5" : "=r"(sre));
    if (!(sre & 1)) return "GICv3 system registers are disabled by firmware";
    asm volatile("msr S3_0_C4_C6_0, %0" ::"r"(0xF0ul));   // ICC_PMR_EL1
    asm volatile("msr S3_0_C12_C12_4, xzr");              // ICC_CTLR_EL1：EOI 一次做完
    asm volatile("msr S3_0_C12_C12_7, %0\n isb" ::"r"(1ul)); // ICC_IGRPEN1_EL1
    return nullptr;
}
} // namespace

namespace zeton::arch {

uint64_t now() { uint64_t v; asm volatile("isb\n mrs %0, cntvct_el0" : "=r"(v)); return v; }

uint64_t irq_end() { return g_cpus_end; }
const char* irq_name() { return g_sgi ? "GICv3" : "GICv2"; }

void irq_stop() { // 停機：什麼中斷都不要再來。還沒 irq_init 也可以叫
    asm volatile("msr cntv_ctl_el0, %0\n isb" ::"r"(2ul));
    if (g_dist) *reinterpret_cast<volatile uint32_t*>(g_dist) = 0; // GICD_CTLR
    asm volatile("dsb sy");
}
const char* irq_init(const PlatformInfo& p) {
    bool v3 = p.irqchip == IrqChip::GicV3;
    if (!v3 && p.irqchip != IrqChip::GicV2) return "no GIC";
    if (!p.timer_irq) return "timer interrupt unknown";
    if (!p.clock_hz) return "counter frequency unknown";
    asm volatile("msr cntv_ctl_el0, %0\n isb" ::"r"(2ul)); // 關、遮
    g_timer = p.timer_irq;
    g_dist = static_cast<volatile uint8_t*>(mm::map_mmio(p.irqchip_base[0], v3 ? 0x10000 : 0x1000));
    if (!g_dist) return "cannot map the GIC distributor";
    g_lines = ((r32(g_dist, 4) & 31) + 1) * 32;
    if (g_lines > 1020) g_lines = 1020;
    r32(g_dist, 0) = 0;
    for (uint32_t i = 32; i < g_lines; i += 32) r32(g_dist, 0x180 + i / 8) = 0xFFFFFFFF; // ICENABLER
    for (uint32_t i = 32; i < g_lines; i += 4) r32(g_dist, 0x400 + i) = kDefaultPrio;
    if (v3) {
        if (const char* e = init_v3(p.irqchip_base[1])) return e;
    } else {
        g_cpu = static_cast<volatile uint8_t*>(mm::map_mmio(p.irqchip_base[1], 0x2000));
        if (!g_cpu) return "cannot map the GIC CPU interface";
        r32(g_dist, 0x180) = 0xFFFFFFFF;
        for (uint32_t i = 0; i < 32; i += 4) r32(g_dist, 0x400 + i) = kDefaultPrio;
        r32(g_dist, 0) = 1;
        r32(g_cpu, 4) = 0xF0; // PMR
        r32(g_cpu, 0) = 1;
    }
    irq_unmask(g_timer);
    return nullptr;
}

void irq_mask(uint32_t n) {
    if (n >= g_lines) return;
    r32(n < 32 && g_sgi ? g_sgi : g_dist, 0x180 + n / 32 * 4) = 1u << (n & 31);
}
void irq_unmask(uint32_t n) {
    if (n >= g_lines) return;
    if (n >= 32) { // 送到這顆 CPU
        if (g_sgi) r64(g_dist, 0x6000 + 8 * n) = g_affinity;
        else g_dist[0x800 + n] = g_dist[0x800]; // ITARGETSR0–7 讀出來是自己的位元
    }
    asm volatile("dsb sy");
    r32(n < 32 && g_sgi ? g_sgi : g_dist, 0x100 + n / 32 * 4) = 1u << (n & 31);
}

bool msi_message(uint32_t, uint64_t&, uint32_t&) { return false; } // 用 DTB 寫的線
bool irq_usable(uint32_t n) { return n >= 32 && n < g_lines; } // 0–31 是每顆 CPU 自己的（含計時器）

void irq_enable() { asm volatile("msr daifclr, #2"); }
void irq_disable() { asm volatile("msr daifset, #2"); }
bool irq_save() { uint64_t f; asm volatile("mrs %0, daif\n msr daifset, #2" : "=r"(f)); return !(f & 1 << 7); }
void wait_for_interrupt() { asm volatile("dsb sy\n wfi\n msr daifclr, #2\n isb\n msr daifset, #2"); } // 遮著也會被叫醒

void set_alarm(uint64_t deadline) {
    asm volatile("msr cntv_cval_el0, %0\n msr cntv_ctl_el0, %1\n isb" ::"r"(deadline), "r"(1ul));
}

} // namespace zeton::arch

void zeton_arch_irq() {
    using namespace zeton;
    uint64_t iar;
    if (g_sgi) asm volatile("mrs %0, S3_0_C12_C12_0\n dsb sy" : "=r"(iar)); // ICC_IAR1_EL1
    else iar = r32(g_cpu, 0x0C);
    uint32_t id = uint32_t(iar) & (g_sgi ? 0xFFFFFF : 0x3FF);
    if (id >= 1020 && id < 1024) return trap::spurious();
    if (id == g_timer) {
        asm volatile("msr cntv_ctl_el0, %0\n isb" ::"r"(2ul)); // 電位觸發：先關掉來源，不然一放行又進來
        trap::timer();
    } else {
        trap::irq(id);
        trap::irq_done();
    }
    if (g_sgi) asm volatile("msr S3_0_C12_C12_1, %0\n isb" ::"r"(iar)); // ICC_EOIR1_EL1
    else r32(g_cpu, 0x10) = uint32_t(iar);
}
