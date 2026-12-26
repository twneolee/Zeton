// Zeton z-init — class init：z-init.scxml（自己的角色：主／備）的程式全部在這裡
#include "init.h"

ZT_CHART("z-init.scxml")

namespace zeton::zi {

namespace {
const char* const kStates[] = {"boot", "standby", "takeover", "suspend", "check", "reclaim", "primary", "backup", "services", "supervise", "rebooting", "alone", nullptr};
} // namespace

class init {
    alignas(16) uint8_t heap[32 << 10];
    scxml::Arena arena;
    scxml::Chart* chart;
    char top[16], where[40];
    Where doing;
    bool busy;                // 正在走這張圖：動作裡再有事件進來只排隊

    void result(const char* ev) { scxml::api().raise(chart, ev); } // 動作的結果：比排隊中的外部事件先處理

  public:
    ZT_ENTER(init, suspend) { // 它也許只是卡住：先停掉，才不會有兩個主的
        call(kInstance[1 - g_me].thread, Method::Suspend);
        table().takeovers = table().takeovers + 1;
        result("done");
    }
    ZT_ENTER(init, check) {
        check_table();
        result("done");
    }
    ZT_ENTER(init, reclaim) {
        teardown_peer();
        if (call(kInstance[g_me].thread, Method::BindNotification, kNote) != Status::Ok) say("[z-init] WARNING: cannot take over the signals\n");
        set_tick(100000);
        if (g_info->console_irq && console_owner() < 0) take_console();
        screen_start();
        result("done");
    }
    ZT_ENTER(init, backup) {
        if (build_peer()) return result("done");
        Line().s("[z-init] WARNING: running without a standby: ").s(g_why).end();
        result("error.peer");
    }
    ZT_ENTER(init, services) {
        life_services();
        fix_start();
        update_start();
        add_start();
        result("done");
    }
    ZT_ENTER(init, rebooting) { 
        say("[z-init] this boot collected a log, asking the kernel to save it and restart\n");
        call(abi::kSlotPower, Method::Reboot);
        result("error.denied"); // 會回來就是沒辦法重開
    }
    ZT_ENTER(init, alone) {
        life_services();
        fix_start();
        update_start();
        add_start();
    }

    bool load(const char* text, size_t size) {
        scxml::Hooks h;
        h.ctx = this;
        h.on_enter = [](void* self, int, const char* state) { static_cast<init*>(self)->enter(state); };
        arena = scxml::Arena{heap, sizeof heap, 0};
        g_why = "out of memory";
        chart = scxml::api().create(&arena);
        if (!chart || !scxml::api().load(chart, text, size, &arena, 0, &h, &g_why) || !has_states(chart, kStates, &g_why)) return false;
        own_chart(chart, text, size);
        return true;
    }
    void start() { scxml::api().start(chart); }
    void event(const char* ev) { // 外面發生的事
        scxml::api().post(chart, ev);
        if (busy) return;
        busy = true;
        scxml::api().process(chart);
        busy = false;
    }
    bool in(const char* state) const { return scxml::api().is(chart, state); }

    Where show(const char* name, const char* state) {
        const Where was = doing;
        doing = {name, state};
        char* d = table().where[g_me];
        size_t n = 0;
        auto add = [&](const char* s) { for (; *s && n < 62; ++s) d[n++] = *s; };
        add(where);
        if (name) { add(" ("); add(name); add("."); add(state); add(")"); }
        d[n] = 0;
        return was;
    }

  private:
    void enter(const char* state) {
        auto put = [](char* d, size_t cap, const char* a, const char* b) {
            size_t n = 0;
            for (; *a && n < cap - 2; ++a) d[n++] = *a;
            if (*b) d[n++] = '.';
            for (; *b && n < cap - 1; ++b) d[n++] = *b;
            d[n] = 0;
        };
        const bool outer = eq(state, "takeover") || eq(state, "primary"), single = eq(state, "boot") || eq(state, "standby");
        if (outer || single) put(top, sizeof top, state, "");
        put(where, sizeof where, top, outer || single ? "" : state);
        show(doing.name, doing.state);
        if (!outer && !g_quiet) Line().s("[z-init] #").d(uint64_t(g_me)).s(" ").s(where).end();
        zt::each_action("init", zt::On::Enter, state, nullptr, [&](const zt::Binding& b) { b.fn(this); });
    }
};
static init g_init;

// 換過的圖只有開機的第一隻會用；備的一律用內建的。不然一張壞圖會先後害死兩隻
bool role_init(bool first) {
    const FileInfo* f = first ? find_file("services/z-init.scxml") : nullptr;
    const bool external = f && g_init.load(reinterpret_cast<const char*>(file_data(f)), f->size);
    if (external) say("[z-init] using services/z-init.scxml\n");
    else {
        if (f) Line().s("[z-init] services/z-init.scxml: ").s(g_why).s("; using the built-in one").end();
        const zt::ChartText& c = builtin_chart("z-init.scxml");
        if (!g_init.load(c.begin, size_t(c.end - c.begin))) return false;
    }
    g_init.start();
    return true;
}
void role(const char* ev) { g_init.event(ev); }
bool role_in(const char* state) { return g_init.in(state); }
Where show_where(const char* name, const char* state) { return g_init.show(name, state); }

const zt::ChartText& builtin_chart(const char* name) {
    extern const zt::ChartText first[] asm("__start_zt_charts");
    const zt::ChartText* c = first;
    while (!eq(c->name, name)) ++c;
    return *c;
}

} // namespace zeton::zi
