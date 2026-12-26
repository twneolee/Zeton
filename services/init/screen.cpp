// Zeton z-init — class screen：z-screen.scxml（畫面現在歸誰，階段二 §9.1）的程式全部在這裡
//
// 任何時候只有一邊在畫。看板的字一直寫在文字頁（board.cpp），所以換人畫時字不會不見。
// 「借出去了」記在服務表：z-init 換人接手，看表就知道現在歸誰。
#include "init.h"

ZT_CHART("z-screen.scxml")

namespace zeton::zi {

namespace {
const char* const kStates[] = {"adopt", "own", "lent", "recalling", "none", nullptr};
bool alive(int id) { const Entry& e = table().e[id]; return e.phase == Phase::None && (e.state == State::Starting || e.state == State::Running || e.state == State::Held); }
} // namespace

class screen {
    alignas(16) uint8_t heap[16 << 10];
    scxml::Arena arena;
    scxml::Chart* chart;
    bool busy;
    int still;                       // 連續幾次看到它沒動
    uint32_t seen;                   // 上次看到它畫到哪裡

    void result(const char* ev) { scxml::api().raise(chart, ev); }

  public:
    ZT_ENTER(screen, adopt) {
        if (!board_open()) return result("error.absent");
        const int id = service_needing(kNeedScreen);
        const bool lent = id >= 0 && alive(id) && table().screen == table().e[id].generation;
        result(lent ? "screen.busy" : "screen.free");
    }
    ZT_ENTER(screen, own) {
        table().screen = 0;
        board_pen(true);
    }
    ZT_ENTER(screen, lent) {         // 順序不能換：先記下來，再停筆，之後圖才會送 screen.yours
        const int id = service_needing(kNeedScreen);
        table().screen = id >= 0 ? table().e[id].generation : 0;
        svc::fence();
        board_pen(false);
        still = 0;
    }
    ZT_ENTER(screen, recalling) { if (!g_quiet) say("[z-init] the screen service has stopped drawing, restarting it\n"); }
    ZT_ENTER(screen, none) {}

    bool load() {
        zt::fills<screen>();
        scxml::Hooks h;
        h.ctx = this;
        h.on_enter = [](void* self, int, const char* st) { zt::each_action("screen", zt::On::Enter, st, nullptr, [&](const zt::Binding& b) { b.fn(self); }); };
        h.send = [](void* self, int, const char* ev, const char* to) {
            const int id = service_needing(kNeedScreen);
            if (id < 0) return;
            if (eq(to, "#_service")) return life_stalled(id);
            if (eq(to + 1, g_services[id].name)) send_event(id, ev, zt::fill("screen", self, ev));
        };
        const zt::ChartText& c = builtin_chart("z-screen.scxml");
        arena = scxml::Arena{heap, sizeof heap, 0};
        g_why = "out of memory";
        chart = scxml::api().create(&arena);
        if (!chart || !scxml::api().load(chart, c.begin, size_t(c.end - c.begin), &arena, 0, &h, &g_why) || !has_states(chart, kStates, &g_why)) return false;
        own_chart(chart, c.begin, size_t(c.end - c.begin));
        return true;
    }
    void start() {
        busy = true;
        scxml::api().start(chart);
        scxml::api().process(chart);
        busy = false;
    }
    void event(const char* ev) {
        if (!chart || !scxml::api().running(chart)) return;
        scxml::api().post(chart, ev);
        if (busy) return;
        busy = true;
        scxml::api().process(chart);
        busy = false;
    }
    bool in(const char* st) const { return chart && scxml::api().is(chart, st); }

    // 每 100 ms 看一次：字變了，它 1 秒都沒畫。字一直在變時它總是慢一步，所以看的是它有沒有往前。數看了幾次，不看時鐘（整台機器被暫停時不會誤判）；停在停點不算
    void tick(uint32_t changes) {
        const int id = in("lent") ? service_needing(kNeedScreen) : -1;
        const uint32_t at = id < 0 ? 0 : uint32_t(status_of(id).progress);
        if (id < 0 || !life_in(id, "running") || at == changes || at != seen) { still = 0; seen = at; return; }
        if (++still < 10) return;
        still = 0;
        event("screen.stalled");
    }
};
static screen g_screen_chart;

bool screen_init() { return g_screen_chart.load(); }
void screen_start() { g_screen_chart.start(); }
bool screen_in(const char* state) { return g_screen_chart.in(state); }
void screen_tick(uint32_t changes) { g_screen_chart.tick(changes); }
void screen_event(const char* ev) { g_screen_chart.event(ev); }

} // namespace zeton::zi
