// Zeton z-init — class fix：z-fix.scxml（AI 的修正提案，階段二 §6.1）的程式全部在這裡
//
// 提案只有一種：把某支服務換回內建的圖。用哪張圖記在服務表（Table::builtin），換人接手也還在；
// 正在試用的那一次不記：接手的 z-init 從 idle 開始，換上去的留著用。
#include "init.h"

ZT_CHART("z-fix.scxml")

namespace zeton::zi {

namespace {
const char* const kStates[] = {"idle", "checking", "trial", "reverting", nullptr};
}

class fix {
    alignas(16) uint8_t heap[16 << 10];
    scxml::Arena arena;
    scxml::Chart* chart;
    bool busy;
    int target, asker;               // 正在處理哪一支、誰提的
    int sender;                      // 現在這個 event 是誰送的
    uint64_t deadline;

    void result(const char* ev) { scxml::api().raise(chart, ev); }
    void say_it(const char* what) { Line().s("[z-init] fix: ").s(g_services[target].name).s(what).end(); }

  public:
    ZT_ENTER(fix, idle) { deadline = 0; }
    ZT_ENTER(fix, checking) {
        const uint32_t bit = 1u << target;
        if (table().e[target].state == State::Off) return result("error.off");
        if (!g_services[target].chart || table().builtin & bit) return result("error.same");
        if (table().tried & bit) return result("error.tried");
        result("done");
    }
    ZT_ENTER(fix, trial) {           // 先換好，圖才會送 cmd.restart
        table().builtin = table().builtin | 1u << target;
        deadline = now() + 30 * g_info->clock_hz;
        say_it(": trying the built-in chart for 30 s");
    }
    ZT_ENTER(fix, reverting) {
        table().tried = table().tried | 1u << target;
        table().builtin = table().builtin & ~(1u << target);
        deadline = 0;
        say_it(": it faulted again, back to the chart it had");
        result("done");
    }

    bool load() {
        scxml::Hooks h;
        h.ctx = this;
        h.on_enter = [](void* self, int, const char* st) { zt::each_action("fix", zt::On::Enter, st, nullptr, [&](const zt::Binding& b) { b.fn(self); }); };
        h.send = [](void* p, int, const char* ev, const char* to) {
            fix& self = *static_cast<fix*>(p);
            if (eq(to, "#_service")) return restart(self.target);
            const int who = scxml::api().is(self.chart, "trial") && eq(ev, "fix.rejected") ? self.sender : self.asker; // 試用中又有人提案：回給那一位
            if (eq(to, "#_asker") && who >= 0) send_event(who, ev, uint64_t(self.target));
        };
        const zt::ChartText& c = builtin_chart("z-fix.scxml");
        arena = scxml::Arena{heap, sizeof heap, 0};
        target = asker = sender = -1;
        g_why = "out of memory";
        chart = scxml::api().create(&arena);
        return chart && scxml::api().load(chart, c.begin, size_t(c.end - c.begin), &arena, 0, &h, &g_why) && has_states(chart, kStates, &g_why);
    }
    void event(const char* ev) {
        if (!chart || !scxml::api().running(chart)) return;
        scxml::api().post(chart, ev);
        if (busy) return;
        busy = true;
        scxml::api().process(chart);
        busy = false;
    }
    void start() { scxml::api().start(chart); }
    bool in(const char* st) const { return chart && scxml::api().is(chart, st); }

    void propose(int from, int id) {
        sender = from;
        if (in("idle")) { target = id; asker = from; }
        event("fix.propose");
    }
    void fault(int id) { if (in("trial") && id == target) event("service.fault"); } // 別的服務當掉和這次試用無關
    void tick() {
        if (!deadline || now() < deadline) return;
        deadline = 0;
        say_it(": 30 s without a fault, keeping the built-in chart");
        event("timeout");
    }
};
static fix g_fix;

bool fix_init() { return g_fix.load(); }
void fix_start() { g_fix.start(); }
bool fix_in(const char* state) { return g_fix.in(state); }
void fix_propose(int from, int id) { g_fix.propose(from, id); }
void fix_fault(int id) { g_fix.fault(id); }
void fix_tick() { g_fix.tick(); }

} // namespace zeton::zi
