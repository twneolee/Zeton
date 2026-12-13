#include <nova/klog.h>
#include <nova/module.h>
#include <nova/supervisor.h>

namespace nova::supervisor {

namespace {

// 目前負責監控的 AI 模組（由 balancer 的狀態決定）
struct Pending {
    int from;
    const char* event;
};
constexpr int kQueue = 16;
Pending g_queue[kQueue];
int g_head = 0, g_tail = 0;

const char* active_monitor() {
    if (scxml::Chart* b = module::chart("balancer")) {
        if (b->is("b_monitors")) return "monitor-b";
        if (b->is("a_monitors")) return "monitor-a";
    }
    return module::chart("monitor-a") ? "monitor-a" : nullptr;
}

void log_head(const char* what, const char* mod) {
    klog::puts("[supervisor] ");
    klog::puts(what);
    klog::puts(" ");
    klog::puts(mod);
}

} // namespace

void on_event(int from_chart, const char* event) {
    int next = (g_tail + 1) % kQueue;
    if (next == g_head) {
        klog::line("supervisor", "queue full, event dropped");
        return;
    }
    g_queue[g_tail] = {from_chart, event};
    g_tail = next;
}

static void handle(int from_chart, const char* event) {
    const module::Descriptor* d = module::get(uint32_t(from_chart));
    if (!d) return;
    // 目前只處理 *.fault 類事件；其他事件記錄下來
    bool fault = false;
    for (const char* p = event; *p; ++p)
        if (p[0] == 'f' && scxml::str_eq(p, "fault")) fault = true;
    if (!fault) {
        log_head("event from", d->name);
        klog::puts(": ");
        klog::puts(event);
        klog::puts(" (ignored)\n");
        return;
    }

    module::report_fault(uint32_t(from_chart), event);
    const char* mon = active_monitor();
    log_head("fault from", d->name);
    klog::puts(": ");
    klog::puts(event);
    klog::puts("  count=");
    klog::dec(d->fault_count);
    klog::puts("  -> ");
    klog::puts(mon ? mon : "(no monitor)");
    klog::puts("\n");
    if (mon) module::post(mon, "module.fault");

    if (d->fault_count <= kMaxRepairs) {
        log_head("repair", d->name);
        klog::puts(": reload last-known-good statechart\n");
        if (mon) module::post(mon, "fix.ready");
        bool ok = module::restore(uint32_t(from_chart));
        if (mon) module::post(mon, ok ? "module.reloaded" : "module.fault");
    } else {
        log_head("give up on", d->name);
        klog::puts(": too many faults, monitor will train for a new fix\n");
        if (mon) module::post(mon, "fix.unknown");
    }
}

bool process() {
    if (g_head == g_tail) return false;
    while (g_head != g_tail) {
        Pending p = g_queue[g_head];
        g_head = (g_head + 1) % kQueue;
        handle(p.from, p.event);
    }
    return true;
}

} // namespace nova::supervisor
