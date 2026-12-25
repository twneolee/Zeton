// Zeton — 模組管理：每個 SCXML 開機模組由 libs/scxml 直譯器執行
#include <zeton/kheap.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/module.h>
#include <zeton/names.h>
#include <zeton/state_action.h>
#include <zeton/trace_out.h>

extern "C" const zt::Object __start_zt_objects[], __stop_zt_objects[];

namespace zeton::module {

namespace {
constexpr uint32_t kMaxModules = 2;
Descriptor g_mods[kMaxModules];
uint32_t g_count = 0;
scxml::Hooks g_hooks;

bool ends_with(const char* s, const char* suffix) {
    uint32_t n = 0, m = 0;
    while (s[n]) ++n;
    while (suffix[m]) ++m;
    if (m > n) return false;
    for (uint32_t i = 0; i < m; ++i)
        if (s[n - m + i] != suffix[i]) return false;
    return true;
}

void copy(char* dst, uint32_t cap, const char* src) {
    uint32_t i = 0;
    for (; i + 1 < cap && src[i]; ++i) dst[i] = src[i];
    dst[i] = 0;
}

Descriptor* find(const char* name) {
    for (uint32_t i = 0; i < g_count; ++i)
        if (scxml::str_eq(g_mods[i].name, name)) return &g_mods[i];
    return nullptr;
}

using names::same_module;
const char* g_kernel_problem = nullptr;

// 登記了動作卻沒有對應的圖：動作永遠不會執行，也不會有別的錯誤訊息
void warn_orphan_actions() {
    for (const zt::Binding* act = zt::bindings_begin(); act != zt::bindings_end(); ++act) {
        bool known = false;
        for (uint32_t i = 0; i < g_count && !known; ++i) known = same_module(act->module, g_mods[i].name);
        for (const zt::Binding* a = zt::bindings_begin(); a != act && !known; ++a) known = scxml::str_eq(a->module, act->module); // 每個模組只印一次
        if (known) continue;
        klog::puts("[module] WARNING: actions for ");
        klog::puts(act->module);
        klog::puts(" have no statechart and will never run\n");
    }
}

// ---- 直譯器 hooks ----
void hook_trace(void*, int chart, scxml::Trace t, uint16_t a, uint16_t b, const char* text) {
    trace::chart_event(chart, t, a, b, text);
}

void run_actions(int chart, zt::On on, const char* state, const char* event) { // 動作故障就停機
    Descriptor& d = g_mods[chart];
    for (const zt::Object* o = __start_zt_objects; o != __stop_zt_objects; ++o)
        if (same_module(o->module, d.name)) zt::each_action(d.name, on, state, event, [&](const zt::Binding& act) { act.fn(o->self); });
}
void hook_enter(void*, int chart, const char* state) { run_actions(chart, zt::On::Enter, state, nullptr); }
void hook_exit(void*, int chart, const char* state) { run_actions(chart, zt::On::Exit, state, nullptr); }
void hook_transition(void*, int chart, const char* state, const char* event) { run_actions(chart, zt::On::Event, state, event); }

void hook_send(void*, int chart, const char* event, const char* target) {
    Descriptor* to = (target && target[0] == '#') ? find(target + 1) : nullptr;
    if (to && to->chart) {
        to->chart->post(event);
        return;
    }
    klog::puts("[module] ");
    klog::puts(g_mods[chart].name);
    klog::puts(" -> ");
    klog::puts(target ? target : "?");
    klog::puts(": ");
    klog::puts(event);
    klog::puts(" (no receiver yet)\n");
}

void hook_log(void*, int chart, const char* label, const char* expr) {
    klog::puts("[");
    klog::puts(g_mods[chart].name);
    klog::puts("] ");
    if (label) klog::puts(label);
    if (expr) { klog::puts(" "); klog::puts(expr); }
    klog::puts("\n");
}

void print_active(const Descriptor& d) {
    klog::Whole w;
    klog::puts("[module] ");
    klog::puts(d.name);
    klog::puts("  active=");
    bool first = true;
    for (int i = 0; i < d.chart->state_count(); ++i)
        if ((d.chart->configuration() >> i & 1) && d.chart->is_atomic(i)) {
            if (!first) klog::puts(",");
            klog::puts(d.chart->state_id(i) ? d.chart->state_id(i) : "?");
            first = false;
        }
    klog::puts("  ep=");
    klog::dec(d.endpoint);
    klog::puts("\n");
}
} // namespace

// 開機檔的 kernel.scxml 沒有或讀不懂：換成映像裡的那份。流程只寫在圖上，不能沒有圖
static void use_builtin_kernel() {
    extern const zt::ChartText builtin[] asm("__start_zt_charts");
    Descriptor* d = nullptr;
    g_kernel_problem = "not in the boot files";
    for (uint32_t i = 0; i < g_count && !d; ++i)
        if (scxml::str_eq(g_mods[i].name, "kernel.scxml")) { // 載入失敗的還叫檔名
            d = &g_mods[i];
            g_kernel_problem = d->load_error;
        }
    if (!d) {
        if (g_count == kMaxModules) return;
        d = &g_mods[g_count++];
        *d = Descriptor{};
    }
    const int idx = int(d - g_mods);
    const char* err = nullptr;
    d->scxml = builtin[0].begin;
    d->scxml_size = uint64_t(builtin[0].end - builtin[0].begin);
    d->chart = scxml::Chart::create(kheap::arena());
    if (!d->chart || !d->chart->load(d->scxml, d->scxml_size, kheap::arena(), idx, g_hooks, &err)) { d->chart = nullptr; return; }
    d->state = State::Loaded;
    d->load_error = nullptr;
    copy(d->name, sizeof d->name, "kernel");
    trace::chart_register(idx, d->scxml, uint32_t(d->scxml_size), d->name);
}
const char* kernel_chart_problem() { return g_kernel_problem; }

void load_all(const BootInfo& bi) {
    g_count = 0;
    scxml::Hooks& hooks = g_hooks;
    hooks.trace = hook_trace;
    hooks.on_enter = hook_enter;
    hooks.on_exit = hook_exit;
    hooks.on_transition = hook_transition;
    hooks.send = hook_send;
    hooks.log = hook_log;

    for (uint32_t i = 0; i < bi.boot_module_count && g_count < kMaxModules; ++i) {
        const BootModule& bm = bi.modules[i];
        if (!ends_with(bm.name, ".scxml") || bm.name[8] == '/') continue; // 其他開機檔不是狀態圖；services/ 底下的是使用者空間服務的
        int idx = int(g_count++);
        Descriptor& d = g_mods[idx];
        d.scxml = static_cast<const char*>(mm::p2v(bm.base));
        d.scxml_size = bm.size;
        d.state = State::Loaded;
        d.load_error = nullptr;
        copy(d.name, sizeof(d.name), bm.name);

        d.chart = scxml::Chart::create(kheap::arena());
        const char* err = nullptr;
        if (!d.chart || !d.chart->load(d.scxml, d.scxml_size, kheap::arena(), idx, hooks, &err)) {
            d.load_error = d.chart ? err : "out of memory";
            d.chart = nullptr;
            d.state = State::Faulted;
            continue;
        }
        if (d.chart->name()[0]) copy(d.name, sizeof(d.name), d.chart->name());
        trace::chart_register(idx, d.scxml, uint32_t(d.scxml_size), d.name);
    }
    if (!chart("kernel")) use_builtin_kernel();
}

scxml::Chart* chart(const char* name) {
    Descriptor* d = find(name);
    return d ? d->chart : nullptr;
}

void start_all() {
    for (uint32_t i = 0; i < g_count; ++i) {
        Descriptor& d = g_mods[i];
        d.endpoint = i + 1; // 日誌用的編號
        if (!d.chart) {
            klog::puts("[module] ");
            klog::puts(d.name);
            klog::puts("  LOAD ERROR: ");
            klog::puts(d.load_error ? d.load_error : "?");
            klog::puts("\n");
            continue;
        }
        if (scxml::str_eq(d.name, "kernel")) continue; // kernel 狀態圖由 class kernel 驅動，已在執行
        d.chart->start();
        d.state = State::Running;
    }
    warn_orphan_actions();
    run_pending();
    print_all();
}

void print_all() {
    for (uint32_t i = 0; i < g_count; ++i)
        if (g_mods[i].chart) print_active(g_mods[i]);
}

void run_pending() {
    for (int round = 0; round < 1000; ++round) {
        bool any = false;
        for (uint32_t i = 0; i < g_count; ++i) {
            scxml::Chart* c = g_mods[i].chart;
            if (c && c->running() && c->has_pending()) {
                c->process();
                any = true;
            }
        }
        if (!any) return;
    }
    klog::line("module", "event storm: run_pending gave up after 1000 rounds");
}

uint32_t count() { return g_count; }
const Descriptor* get(uint32_t index) { return index < g_count ? &g_mods[index] : nullptr; }

int find_index(const char* name) {
    for (uint32_t i = 0; i < g_count; ++i)
        if (scxml::str_eq(g_mods[i].name, name)) return int(i);
    return -1;
}

bool post(const char* name, const char* event) {
    Descriptor* d = find(name);
    if (!d || !d->chart) return false;
    d->chart->post(event);
    return true;
}

bool reload(uint32_t index, const char* new_scxml, uint64_t size, const char** error) {
    if (index >= g_count || !new_scxml || !size) return false;
    Descriptor& d = g_mods[index];
    // 先在新的 Chart 上載入；失敗就保留舊的，模組照常運作
    // 註：arena 不回收，舊的狀態圖記憶體留著（頁框配置器完成後改為釋放）
    scxml::Chart* fresh = scxml::Chart::create(kheap::arena());
    const char* err = nullptr;
    if (!fresh || !fresh->load(new_scxml, size, kheap::arena(), int(index), g_hooks, &err)) {
        if (error) *error = fresh ? err : "out of memory";
        klog::puts("[module] reload ");
        klog::puts(d.name);
        klog::puts(" FAILED: ");
        klog::puts(fresh ? (err ? err : "?") : "out of memory");
        klog::puts(" (old statechart kept)\n");
        return false;
    }
    if (fresh->name()[0] && !scxml::str_eq(fresh->name(), d.name)) {
        if (error) *error = "statechart name does not match module";
        klog::puts("[module] reload ");
        klog::puts(d.name);
        klog::puts(" FAILED: name mismatch\n");
        return false;
    }
    d.state = State::Reloading;
    d.chart = fresh;
    d.scxml = new_scxml;
    d.scxml_size = size;
    d.load_error = nullptr;
    trace::chart_register(int(index), new_scxml, uint32_t(size), d.name);
    fresh->start();
    d.state = State::Running;
    klog::puts("[module] ");
    klog::puts(d.name);
    klog::puts(" reloaded\n");
    print_active(d);
    return true;
}

} // namespace zeton::module
