// Zeton kernel — 核心的狀態圖宿主（說明見 zeton/charts.h）
#include <zeton/charts.h>
#include <zeton/kheap.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/names.h>
#include <zeton/state_action.h>
#include <zeton/trace_out.h>

extern "C" const zt::Object __start_zt_objects[], __stop_zt_objects[];
extern "C" const zt::ChartText __start_zt_charts[], __stop_zt_charts[];

namespace zeton::charts {

namespace {
scxml::Chart *g_kernel = nullptr, *g_child = nullptr;
#ifndef ZETON_RELEASE
const char* g_child_id = ""; // <invoke> 的 id
#endif

void run_actions(int chart, zt::On on, const char* state, const char* event) { // 動作故障就停機
#ifdef ZETON_RELEASE
    const char* name = "kernel";
    (void)chart;
#else
    const char* name = chart ? "bdm" : "kernel";
#endif
    for (const zt::Object* o = __start_zt_objects; o != __stop_zt_objects; ++o)
        if (names::same_module(o->module, name)) zt::each_action(name, on, state, event, [&](const zt::Binding& act) { act.fn(o->self); });
}
#ifndef ZETON_RELEASE
void invoke(void*, int, const char* id, const char* type, const char* src);
void cancel(void*, int, const char* id) {
    if (!g_child || !scxml::str_eq(id, g_child_id)) return;
    g_child->cancel();
    g_child = nullptr;
}
#endif
scxml::Hooks hooks() {
    scxml::Hooks h;
#ifndef ZETON_RELEASE
    h.trace = [](void*, int chart, scxml::Trace t, uint16_t a, uint16_t b, const char* text) { trace::chart_event(chart, t, a, b, text); };
#endif
    h.on_enter = [](void*, int chart, const char* state) { run_actions(chart, zt::On::Enter, state, nullptr); };
    h.on_exit = [](void*, int chart, const char* state) { run_actions(chart, zt::On::Exit, state, nullptr); };
    h.on_transition = [](void*, int chart, const char* state, const char* event) { run_actions(chart, zt::On::Event, state, event); };
    h.log = [](void*, int, const char* label, const char* expr) {
        klog::puts("[kernel] ");
        if (label) klog::puts(label);
        if (expr) { klog::puts(" "); klog::puts(expr); }
        klog::puts("\n");
    };
#ifndef ZETON_RELEASE // 出貨版沒有 bdm：圖上有 <invoke> 就不收，不能悄悄略過
    h.on_invoke = invoke;
    h.on_cancel = cancel;
#endif
    return h;
}
// 內建的圖；沒有 = nullptr
const zt::ChartText* builtin(const char* file) {
    for (const zt::ChartText* c = __start_zt_charts; c != __stop_zt_charts; ++c) if (scxml::str_eq(c->name, file)) return c;
    return nullptr;
}
scxml::Chart* open(int id, const char* text, uint64_t size, const char* name, const char** why) {
    scxml::Chart* c = scxml::Chart::create(kheap::arena());
    const scxml::Hooks h = hooks();
    *why = "out of memory";
    if (!c || !c->load(text, size, kheap::arena(), id, h, why)) return nullptr;
    if (!scxml::str_eq(c->name(), name)) { *why = "the chart has another name"; return nullptr; }
    trace::chart_register(id, text, uint32_t(size), name);
    return c;
}
#ifndef ZETON_RELEASE
// 只收同一支程式裡的子圖。zeton:service 要由 z-init 啟動，這時候還沒有它
void invoke(void*, int, const char* id, const char* type, const char* src) {
    const zt::ChartText* t = (!type || scxml::str_eq(type, "scxml")) && src ? builtin(src) : nullptr;
    const char* why = "only type=\"scxml\" with a chart inside the kernel";
    if (t && !g_child) g_child = open(1, t->begin, uint64_t(t->end - t->begin), "bdm", &why);
    if (!g_child) { klog::line("kern", why); return g_kernel->raise("error.invoke"); }
    g_child_id = id;
    g_child->start();
}
#endif
} // namespace

scxml::Chart* load(const BootInfo& bi, const char** why) {
    const char* problem = "not in the boot files";
    for (uint32_t i = 0; i < bi.boot_module_count && !g_kernel; ++i)
        if (const BootModule& m = boot_module(bi, i); scxml::str_eq(m.name, "kernel.scxml")) g_kernel = open(0, static_cast<const char*>(mm::p2v(m.base)), m.size, "kernel", &problem);
    *why = g_kernel ? nullptr : problem;
    if (const zt::ChartText* t = builtin("kernel.scxml"); t && !g_kernel) g_kernel = open(0, t->begin, uint64_t(t->end - t->begin), "kernel", &problem);
    return g_kernel;
}
scxml::Chart* kernel() { return g_kernel; }
scxml::Chart* child() { return g_child; }

void print_active(const char* head) {
    if (!g_kernel) return;
    klog::Whole w;
    klog::puts(head);
    for (int i = 0; i < g_kernel->state_count(); ++i)
        if ((g_kernel->configuration() >> i & 1) && g_kernel->is_atomic(i)) { klog::puts(" "); klog::puts(g_kernel->state_id(i) ? g_kernel->state_id(i) : "?"); }
    klog::puts("\n");
}

} // namespace zeton::charts
