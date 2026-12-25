// Zeton — 例外與中斷的共用部分（說明見 zeton/trap.h）
#include <zeton/charts.h>
#include <zeton/ipc.h>
#include <zeton/irq.h>
#include <zeton/klog.h>
#include <zeton/root.h>
#include <zeton/statemap_lookup.h>
#include <zeton/thread.h>
#include <zeton/trap.h>

namespace zeton {

namespace {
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

} // namespace

void trap::panic(const arch::Context& c, const FaultInfo& f) {
    static bool nested = false;
    if (nested) arch::halt_forever(); // 印的時候又出錯：不要無限重來
    nested = true;
    print_fault(c, f);
    charts::print_active("[trap] kernel state:");
    arch::ctx_print(c);
    klog::line("kern", "halted");
    klog::die();
}

void trap::fault(arch::Context& c, const FaultInfo& f) {
    ZETON_TRAP("fault");
    if (arch::ctx_is_user(c) && !f.fatal) { // 使用者程式自己的錯：只停那條執行緒
        thread::fault(sched::current(), c, f);
        if (g_root.init_lost) init::lost();
        ZETON_TRAP("done");
        return leaving();
    }
    ZETON_TRAP("error.kernel"); // 核心自己的錯：停機
    panic(c, f);
}

arch::Context* trap::syscall(arch::Context& c) {
    zeton::syscall(c);
    if (g_root.init_lost) init::lost();
    ZETON_TRAP("done");
    leaving();
    return &g_root.current->ctx;
}

void trap::timer() {
    ZETON_TRAP("timer");
    g_root.irqs = g_root.irqs + 1;
    g_root.wake = 1;
    g_root.timer_irqs = g_root.timer_irqs + 1;
    sched::on_timer();
    ZETON_TRAP("done");
}

void trap::irq(uint32_t n) {
    ZETON_TRAP("irq");
    g_root.irqs = g_root.irqs + 1;
    g_root.wake = 1;
    if (irq::fired(n)) { // 交給使用者空間的驅動了
    } else if (n && n == g_root.console_irq) {
        while (arch::early_console_getc() >= 0) {} // z-init 還沒接手：讀掉就好
    } else {
        g_root.stray_irqs = g_root.stray_irqs + 1;
        arch::irq_mask(n);
    }
}

void trap::leaving() {
    sched::leave();
    ZETON_TRAP("done");
}

void trap::init(const PlatformInfo& p) { g_root.console_irq = p.console_irq; }

bool trap::wake_pending() { return g_root.wake; }
void trap::clear_wake() { g_root.wake = 0; }

} // namespace zeton
