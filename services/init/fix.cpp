// Zeton z-init — class fix：z-fix.scxml（AI 的修正提案，階段二 §6.1）的程式全部在這裡
//
// 提案只有一種：把某支服務換回內建的圖。用哪張圖記在服務表（Table::builtin）。
// 做到哪一步也記在服務表（Table::fix_step），**先記再動手**：做到一半當掉，接手的 z-init 重做一次，做兩次結果也一樣。
#include "init.h"

ZT_CHART("z-fix.scxml")

namespace zeton::zi {

namespace {
const char* const kStates[] = {"adopt", "idle", "checking", "applying", "trial", "reverting", nullptr};
}

class fix {
    alignas(16) uint8_t heap[16 << 10];
    scxml::Arena arena;
    scxml::Chart* chart;
    bool busy;
    int target, asker;               // 正在處理哪一支、誰提的
    int sender, wanted;              // 現在這個提案是誰送的、要換哪一支
    uint64_t deadline;

    void note(FixStep step) {        // 記下來。測試：記完、還沒動手時害死自己
        table().fix_target = uint32_t(target);
        table().fix_step = uint32_t(step);
        svc::fence();
        if (table().fix_poison != uint32_t(step) || step == FixStep::None) return;
        table().fix_poison = 0;
        *reinterpret_cast<volatile int*>(g_info->magic - abi::kInitInfoMagic) = 1;
    }
    void result(const char* ev) { scxml::api().raise(chart, ev); }
    void say_it(const char* what) { Line().s("[z-init] fix: ").s(g_services[target].name).s(what).end(); }

  public:
    void fill(msg::fix::accepted& m) { m.service = svc::number_of_index(uint32_t(target)); }
    void fill(msg::fix::rejected& m) { m.service = svc::number_of_index(uint32_t(wanted)); }

    ZT_ENTER(fix, adopt) {
        const auto step = FixStep(table().fix_step);
        const uint32_t id = table().fix_target;
        if (step == FixStep::None || step > FixStep::Undoing || id >= uint32_t(g_count)) return result("fix.none");
        target = int(id);
        if (step == FixStep::Undoing) return result("fix.undoing");
        // 記著「試用中」，但現在這一代不是用新的圖啟動的：不然試的是舊圖
        result(step == FixStep::Trying && table().fix_generation == table().e[id].generation ? "fix.trying" : "fix.switching");
    }
    ZT_ENTER(fix, idle) {
        deadline = 0;
        note(FixStep::None);
    }
    ZT_ENTER(fix, checking) {
        const uint64_t mine = bit(target);
        if (table().e[target].state == State::Off) return result("error.off");
        if (!has_chart(target) || table().builtin & mine) return result("error.same");
        if (table().tried & mine) return result("error.tried");
        result("done");
    }
    ZT_ENTER(fix, applying) {        // 先換好，圖才會送 cmd.restart
        note(FixStep::Switching);
        table().builtin = table().builtin | bit(target);
        say_it(": trying the built-in chart for 30 s");
        result("done");
    }
    ZT_ENTER(fix, trial) {
        note(FixStep::Trying);
        deadline = now() + (table().fix_ms ? table().fix_ms * ms() : 30 * g_info->clock_hz);
    }
    ZT_ENTER(fix, reverting) {
        deadline = 0;
        note(FixStep::Undoing);
        table().tried = table().tried | bit(target);
        table().builtin = table().builtin & ~(bit(target));
        say_it(": it faulted again, back to the chart it had");
        result("done");
    }

    bool load() {
        zt::fills<fix>();
        scxml::Hooks h;
        h.ctx = this;
        h.on_enter = [](void* self, int, const char* st) { zt::each_action("fix", zt::On::Enter, st, nullptr, [&](const zt::Binding& b) { b.fn(self); }); };
        h.send = [](void* p, int, const char* ev, const char* to) {
            fix& self = *static_cast<fix*>(p);
            if (eq(to, "#_service")) return restart(self.target);
            const int who = scxml::api().is(self.chart, "trial") && eq(ev, "fix.rejected") ? self.sender : self.asker; // 試用中又有人提案：回給那一位
            if (eq(to, "#_asker") && who >= 0) send_event(who, ev, zt::fill("fix", p, ev));
        };
        const zt::ChartText& c = builtin_chart("z-fix.scxml");
        arena = scxml::Arena{heap, sizeof heap, 0};
        target = asker = sender = wanted = -1;
        g_why = "out of memory";
        chart = scxml::api().create(&arena);
        if (!chart || !scxml::api().load(chart, c.begin, size_t(c.end - c.begin), &arena, 0, &h, &g_why) || !has_states(chart, kStates, &g_why)) return false;
        own_chart(chart, c.begin, size_t(c.end - c.begin));
        return true;
    }
    void event(const char* ev) {
        if (!chart || !scxml::api().running(chart)) return;
        scxml::api().post(chart, ev);
        if (busy) return;
        busy = true;
        scxml::api().process(chart);
        busy = false;
    }
    void start() {
        if (scxml::api().running(chart)) return;
        busy = true;
        scxml::api().start(chart);
        scxml::api().process(chart);
        busy = false;
    }
    bool in(const char* st) const { return chart && scxml::api().is(chart, st); }

    void propose(int from, int id) {
        sender = from;
        wanted = id;
        if (in("idle")) { target = id; asker = from; }
        event("agent.propose");
    }
    void fault(int id) { // 別的服務當掉和這次試用無關。applying：一重啟就起不來，先排著，進 trial 才處理
        if ((in("trial") || in("applying")) && id == target) event("service.fault");
    }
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
