// Zeton — 例外與中斷的共用部分（說明見 zeton/trap.h）
#include <zeton/ipc.h>
#include <zeton/irq.h>
#include <zeton/klog.h>
#include <zeton/module.h>
#include <zeton/root.h>
#include <zeton/statemap_lookup.h>
#include <zeton/thread.h>
#include <zeton/trap.h>

namespace zeton {

namespace {
// 正在執行的模組動作。動作可能一層包一層（kernel 的 modules state 啟動其他模組），所以串起來
struct Guard {
    arch::JumpBuf jb;
    const char *module, *state;
    Guard* prev;
};
Guard* g_guard = nullptr;

// 主控台收到的字：中斷放進來、kmod 拿走，一邊只改一個索引
constexpr uint32_t kRing = 64;
volatile uint8_t g_ring[kRing];
volatile uint32_t g_ring_in = 0, g_ring_out = 0;

void print_fault(const arch::Context& c, const FaultInfo& f) {
    static const char* const kinds[] = {"read", "write", "exec", "illegal", "other", "break", "arith", "fpu"};
    klog::puts("\n[trap] ");
    klog::puts(kinds[uint32_t(f.kind)]);
    klog::puts(" (");
    klog::puts(f.name);
    klog::puts(")  code=");
    klog::hex(f.code);
    klog::puts("  addr=");
    klog::hex(f.addr);
    klog::puts("\n[trap] pc ");
    statemap::describe(arch::ctx_pc(c));
}

[[noreturn]] void panic(const arch::Context& c, const FaultInfo& f) {
    static bool nested = false;
    if (nested) arch::halt_forever(); // 印的時候又出錯：不要無限重來
    nested = true;
    print_fault(c, f);
    if (scxml::Chart* k = module::chart("kernel")) {
        klog::puts("[trap] kernel state:");
        for (int i = 0; i < k->state_count(); ++i)
            if ((k->configuration() >> i & 1) && k->is_atomic(i)) { klog::puts(" "); klog::puts(k->state_id(i) ? k->state_id(i) : "?"); }
        klog::puts("\n");
    }
    if (g_guard) {
        klog::puts("[trap] in action ");
        klog::puts(g_guard->module);
        klog::puts(".");
        klog::puts(g_guard->state);
        klog::puts("\n");
    }
    arch::ctx_print(c);
    klog::line("kern", "halted");
    arch::halt_forever();
}
} // namespace

void trap_fault(arch::Context& c, const FaultInfo& f) {
    if (arch::ctx_is_user(c) && !f.fatal) { // 使用者程式自己的錯：只停那條執行緒
        thread::fault(sched::current(), c, f);
        return sched::leave();
    }
    // 只救模組的動作，而且當時要開著中斷：關中斷表示核心正在改共用資料（或正在處理中斷），丟掉會留下改到一半的東西
    if (!g_guard || f.fatal || !arch::ctx_irqs_on(c)) panic(c, f);
    print_fault(c, f);
    klog::puts("[trap] action ");
    klog::puts(g_guard->module);
    klog::puts(".");
    klog::puts(g_guard->state);
    klog::puts(" dropped\n");
    arch::ctx_unwind(c, &g_guard->jb);
}

arch::Context* trap_syscall(arch::Context& c) {
    syscall(c);
    sched::leave();
    return &g_root.current->ctx;
}

void trap_irq(uint32_t irq) {
    g_root.irqs = g_root.irqs + 1;
    g_root.wake = 1;
    if (irq == kTimerIrq) {
        g_root.timer_irqs = g_root.timer_irqs + 1;
        sched::on_timer();
    } else if (irq::fired(irq)) { // 交給使用者空間的驅動了
    } else if (irq && irq == g_root.console_irq) {
        for (int ch; (ch = arch::early_console_getc()) >= 0;) trap::console_feed(ch);
    } else {
        g_root.stray_irqs = g_root.stray_irqs + 1;
        arch::irq_mask(irq);
    }
}

namespace trap {

void init(const PlatformInfo& p) { g_root.console_irq = p.console_irq; }

bool run_guarded(const char* module, const char* state, void (*fn)()) {
    Guard g;
    g.module = module;
    g.state = state;
    g.prev = g_guard;
    g_guard = &g;
    asm volatile("" ::: "memory");
    bool ok = zeton_guarded_call(fn, &g.jb) == 0;
    asm volatile("" ::: "memory");
    g_guard = g.prev;
    return ok;
}

bool wake_pending() { return g_root.wake; }
void clear_wake() { g_root.wake = 0; }

void console_feed(int ch) {
    g_root.wake = 1;
    uint32_t next = (g_ring_in + 1) % kRing;
    if (next == g_ring_out) return; // 滿了就丟
    g_ring[g_ring_in] = uint8_t(ch);
    g_ring_in = next;
}

int console_char() {
    if (g_ring_out == g_ring_in) return -1;
    int ch = g_ring[g_ring_out];
    g_ring_out = (g_ring_out + 1) % kRing;
    return ch;
}

} // namespace trap
} // namespace zeton
