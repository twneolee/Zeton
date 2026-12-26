// Zeton — riscv64 中斷與計時器：PLIC（S-mode）、SBI 計時器、time CSR
// 韌體表格沒寫 PLIC 時（QEMU 8.x 的 ACPI）只有計時器能用
#include <zeton/arch.h>
#include <zeton/mm.h>
#include <zeton/trap.h>

namespace {
// 硬體的位置：從 BootInfo 就能重新算出來，所以不放 KernelRoot
volatile uint32_t* g_prio = nullptr;   // 每個來源一個字
volatile uint32_t* g_enable = nullptr; // 這個 context 的開關位元
volatile uint32_t* g_ctx = nullptr;    // [0] 門檻、[1] 認領／完成
uint32_t g_sources = 0;
bool g_time_ext = false;
constexpr uint64_t STIE = 1 << 5, SEIE = 1 << 9;

long sbi(long ext, long fn, long a, long* value = nullptr) {
    register long a0 asm("a0") = a;
    register long a1 asm("a1") = 0;
    register long a6 asm("a6") = fn;
    register long a7 asm("a7") = ext;
    asm volatile("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
    if (value) *value = a1;
    return a0;
}
constexpr long kTime = 0x54494D45;
} // namespace

namespace zeton::arch {

uint64_t now() { uint64_t v; asm volatile("rdtime %0" : "=r"(v)); return v; }

uint64_t irq_end() { return 0; }
const char* irq_name() { return g_prio ? "PLIC" : "SBI timer only"; }

const char* irq_init(const PlatformInfo& p) {
    if (!p.clock_hz) return "timebase frequency unknown";
    asm volatile("csrw sie, zero");
    long has = 0;
    g_time_ext = sbi(0x10, 3, kTime, &has) == 0 && has; // 沒有就用舊版的 set_timer
    if (p.irqchip == IrqChip::Plic) {
        uint64_t base = p.irqchip_base[0], ctx = p.irqchip_base[2];
        g_sources = p.irq_count > 1024 ? 1024 : p.irq_count;
        g_prio = static_cast<volatile uint32_t*>(mm::map_mmio(base, 0x1000));
        g_enable = static_cast<volatile uint32_t*>(mm::map_mmio(base + 0x2000 + 0x80 * ctx, 0x80));
        g_ctx = static_cast<volatile uint32_t*>(mm::map_mmio(base + 0x200000 + 0x1000 * ctx, 0x1000));
        if (!g_prio || !g_enable || !g_ctx) return "cannot map the PLIC";
        for (uint32_t i = 0; i < (g_sources + 31) / 32; ++i) g_enable[i] = 0;
        g_ctx[0] = 0;
        asm volatile("csrs sie, %0" ::"r"(SEIE));
    }
    return nullptr;
}

// 遮住 = 優先權 0，不是關掉開關位元：沒有開的來源，PLIC 會忽略「完成」，而我們是遮住以後才完成的——
// 那條線就永遠停在處理中，再也不會有中斷
void irq_mask(uint32_t n) {
    if (n && n < g_sources && g_prio) g_prio[n] = 0;
}
void irq_unmask(uint32_t n) {
    if (!n || n >= g_sources || !g_prio) return;
    g_prio[n] = 1;
    g_enable[n / 32] = g_enable[n / 32] | 1u << (n & 31);
}

bool msi_message(uint32_t, uint64_t&, uint32_t&) { return false; } // 用 DTB 寫的線
bool irq_usable(uint32_t n) { return g_prio && n && n < g_sources; }

void irq_enable() { asm volatile("csrsi sstatus, 2"); }
void irq_disable() { asm volatile("csrci sstatus, 2"); }
bool irq_save() { uint64_t f; asm volatile("csrrci %0, sstatus, 2" : "=r"(f)); return f & 2; }
void wait_for_interrupt() { asm volatile("wfi\n csrsi sstatus, 2\n csrci sstatus, 2"); } // 關著也會被叫醒

void set_alarm(uint64_t deadline) {
    if (g_time_ext) sbi(kTime, 0, long(deadline));
    else sbi(0, 0, long(deadline));
    asm volatile("csrs sie, %0" ::"r"(STIE));
}

} // namespace zeton::arch

void zeton_arch_irq(uint64_t cause) {
    using namespace zeton;
    if (cause == 5) {
        asm volatile("csrc sie, %0" ::"r"(STIE)); // 下次 set_alarm 才會清掉 pending，先關起來
        trap::timer();
    } else if (cause == 9 && g_ctx) {
        uint32_t n = g_ctx[1];
        if (!n) return trap::spurious();
        do { // 等著的線一次全部收完
            trap::irq(n);
            g_ctx[1] = n;
        } while ((n = g_ctx[1]));
        trap::irq_done();
    } else {
        trap::irq(kStrayIrq);
        trap::irq_done();
    }
}
