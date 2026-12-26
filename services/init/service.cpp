// Zeton z-init — class service：z-service.scxml（一支服務的一生，設計 §10.8）的程式全部在這裡。每支服務一個物件
//
// 圖決定「接下來做什麼」，這裡只補每個 state 要做的事，做完把結果送成事件。
// 圖的位置不是事實，服務表才是：每次改變都先寫服務表，接手的 z-init 從 adopt 照表重新判斷。
#include "init.h"

ZT_CHART("z-service.scxml")

namespace zeton::zi {

namespace {
constexpr uint64_t kHeapVa = 0x2C000000, kHeapPages = 8; // 每份圖 32 KB，用到才切
enum class Cause : uint8_t { None, Command, Fault, Timeout, Error };

const char* const kStates[] = {"adopt", "off", "waiting", "starting", "running", "inspecting", "held", "stopping", "retiring", "quarantined", "gave_up", nullptr};
bool g_external = false; // 用開機檔換的那份

Entry& entry(int id) { return table().e[id]; }

void stop_children(int id) {
    for (int i = 0; i < g_count; ++i)
        if (entry(i).owner == id + 1) life_stop(i, false);
}
void leave_owner(int id, svc::RingOp op) { // 告訴叫它起來的那一方，從此不歸它管
    Entry& e = entry(id);
    const int owner = e.owner, handle = e.handle;
    e.owner = 0;
    seal(e);
    tell_owner(owner, op, handle);
}

bool deps_ready(int id) { // after 只決定順序：等過一次就好，之後對方當掉不影響它
    for (int i = 0; i < g_count; ++i)
        if (g_services[id].after >> i & 1 && entry(i).state != State::Running && entry(i).state != State::Held) return false;
    // 驅動等找裝置找完一輪。負責找的那支不在了（放棄、沒有這支）就不等：沒有裝置也照樣啟動
    if (g_services[id].device[0] && !devices_finished()) {
        const int finder = find_need(kNeedDevices);
        if (finder >= 0 && entry(finder).state != State::Abandoned && entry(finder).state != State::Refused) return false;
    }
    return true;
}

} // namespace

// service.proto 的 fault_kind 要和核心的 FaultKind 一樣（多一種也要兩邊一起加）
constexpr bool same_kinds() {
    constexpr abi::FaultKind k[] = {abi::FaultKind(0), abi::FaultKind::Page, abi::FaultKind::Illegal, abi::FaultKind::Break, abi::FaultKind::Arith, abi::FaultKind::Fpu, abi::FaultKind::Other};
    constexpr uint8_t m[] = {msg::service::FAULT_KIND_UNSPECIFIED, msg::service::FAULT_KIND_PAGE, msg::service::FAULT_KIND_ILLEGAL, msg::service::FAULT_KIND_BREAK, msg::service::FAULT_KIND_ARITH, msg::service::FAULT_KIND_FPU, msg::service::FAULT_KIND_OTHER};
    size_t names = 0;
    while (msg::e_service_fault_kind[names].name) ++names;
    for (size_t i = 0; i < sizeof m; ++i) if (m[i] != i || uint32_t(k[i]) != i) return false;
    return names == sizeof m;
}
static_assert(same_kinds(), "service.proto 的 fault_kind 和 abi.h 的 FaultKind 不一樣");

class service {
    int id;
    scxml::Chart* chart;
    scxml::Arena arena;
    const char* state;      // 目前在哪個 state（圖上的 id）
    uint64_t deadline;      // 0 = 沒有；離開 state 就取消
    bool busy;              // 正在走這張圖：外面再有事件進來只排隊
    Cause cause;            // 為什麼要停下來
    bool refused, finished; // 這個檔不能用；它自己走到 <final>
    bool trap;              // 停在停點、中斷點或走完一步，不是當掉

    void result(const char* ev) { scxml::api().raise(chart, ev); } // 動作的結果：比排隊中的外部事件先處理

    template <class M> bool tell(M m) { fill(m); return tell_debugd(id, M::kName, svc::pack(m)); }

  public:
    // 圖上送出去的都說是哪一支
    void fill(msg::service::fault& m) { m = {.service = svc::number_of_index(uint32_t(id)), .kind = uint8_t(g_last.id == id ? uint32_t(g_last.kind) : 0)}; }
    void fill(msg::service::trap& m) { m = {.service = svc::number_of_index(uint32_t(id)), .kind = uint8_t(g_last.kind)}; }
    void fill(msg::service::up& m) { m.service = svc::number_of_index(uint32_t(id)); }
    void fill(msg::service::held& m) { m.service = svc::number_of_index(uint32_t(id)); }
    void fill(msg::service::gone& m) { m.service = svc::number_of_index(uint32_t(id)); }

    ZT_ENTER(service, adopt) {
        const Entry& e = entry(id);
        switch (e.state) {
        case State::Quarantined: return result("table.suspect");
        case State::Abandoned:
        case State::Refused: refused = e.state == State::Refused; return result("table.gave_up");
        case State::Off: return result(g_services[id].on_invoke && !e.owner ? "table.off" : "table.new");
        default: return result("table.running");
        }
    }
    ZT_ENTER(service, waiting) {
        if (g_services[id].elf) {
            if (deps_ready(id)) result("deps.ready"); // 還沒：等別人跑起來時再看（running）
            return;
        }
        if (!entry(id).owner) return; // 一直等，不算故障
        leave_owner(id, svc::RingOp::InvokeError);
        result("cmd.stop");
    }
    ZT_ENTER(service, starting) {
        if (g_services[id].on_invoke && !entry(id).owner) return result("cmd.stop"); // 叫它的人已經走了
        begin(id, Phase::Start);
        if (table().poison == uint32_t(id) + 1) *reinterpret_cast<volatile int*>(g_info->magic - abi::kInitInfoMagic) = 1; // 測試：這支服務會害死 z-init
        if (table().unbuildable == uint32_t(id) + 1) g_why = "told to fail"; // 測試：一直啟動失敗
        else if (service_build(id, &refused)) {
            finish(id, State::Starting);
            deadline = now() + 5 * g_info->clock_hz;
            return;
        }
        Line().s("[z-init] ").s(g_services[id].name).s(refused ? ": refused, " : ": cannot start, ").s(g_why).end();
        cause = Cause::Error;
        result("error.start");
    }
    ZT_ENTER(service, running) {
        const bool was_held = entry(id).state == State::Held; // 從停著繼續；接手的 z-init 看到的也是
        if (entry(id).state != State::Running) {
            entry(id).state = State::Running;
            seal(entry(id));
        }
        publish(id);
        for (int i = 0; i < g_count; ++i)
            if (g_services[i].after >> id & 1 && life_in(i, "waiting") && deps_ready(i)) life_event(i, "deps.ready");
        if (was_held) service_wake(id); // 最後才放：它一跑起來就可能又停住
    }
    ZT_ENTER(service, inspecting) { // 讓 z-debugd 抄現場、決定要不要停著；它不在就自己看完往下走
        trap = g_last.id == id && g_last.stop;
        if (!trap && !g_quiet) report_fault(id);
        cause = Cause::Fault;
        if (!trap) write_scene(id);
        if (g_last.id == id && g_last.kept && (trap ? tell(msg::service::trap{}) : tell(msg::service::fault{}))) {
            deadline = now() + g_info->clock_hz / 2;
            return;
        }
        if (trap) debug_of(id).enabled = 0; // 停點還開著，可是沒有人會叫它繼續
        result("target.done");
    }
    ZT_ENTER(service, held) {
        entry(id).state = State::Held;
        seal(entry(id));
        cause = Cause::None; // 停著給人看的，不算故障
        Msg r; // 故障停著的不能再 Suspend：那等於不救它，存著的回覆就沒用了
        if (invoke(&r, base(id) + kThread, Method::GetRegs) == Status::Ok && ThreadState(r.mr[2]) != ThreadState::Faulted) call(base(id) + kThread, Method::Suspend);
    }
    ZT_ENTER(service, stopping) {
        if (trap && cause == Cause::Fault && !g_quiet && g_last.id == id) report_fault(id); // 停在斷點指令，沒有人要看：和當掉一樣
        trap = false;
        stop_children(id);
        begin(id, Phase::Stop); // 接著的 starting 才寫「完成」：中間死掉的話，接手的人看得出做到一半
        service_teardown(id);   // 先收回記憶體、清通道，才說它不在了：別人聽到以後就可以接手它的東西
        publish(id);
        Entry& e = entry(id);
        const char* next = "done";
        if (cause == Cause::Command) e.faults = 0;
        else {
            if (cause == Cause::Fault || cause == Cause::Timeout || cause == Cause::Error) {
                const uint64_t t = now();
                if (!e.faults || t - e.window > 30 * g_info->clock_hz) { e.window = t; e.faults = 0; }
                if (++e.faults > 3) next = "limit";
            }
            if (refused) next = "error.refused"; // 再試也一樣
            if (eq(next, "done")) ++e.restarts;
        }
        if (cause == Cause::Timeout && !g_quiet) Line().s("[z-init] ").s(g_services[id].name).s(": not ready within 5 s").end();
        if (eq(next, "limit")) Line().s("[z-init] ").s(g_services[id].name).s(": faulted 4 times in 30 s, giving up").end();
        seal(e);
        cause = Cause::None;
        result(next);
    }
    ZT_ENTER(service, retiring) {
        stop_children(id);
        begin(id, Phase::Stop);
        service_teardown(id);
        if (finished) leave_owner(id, svc::RingOp::InvokeDone);
        finished = false;
        entry(id).owner = 0;
        finish(id, State::Off);
        publish(id);
        calls_gone(id);
        result("done");
    }
    ZT_ENTER(service, quarantined) { call(base(id) + kThread, Method::Suspend); publish(id); }
    ZT_ENTER(service, gave_up) {
        stop_children(id);
        service_teardown(id);
        leave_owner(id, svc::RingOp::InvokeError);
        finish(id, refused ? State::Refused : State::Abandoned);
        refused = false;
        publish(id);
        calls_gone(id);
    }

    void init(int n, uint64_t heap) {
        id = n;
        arena = scxml::Arena{reinterpret_cast<uint8_t*>(heap), kHeapPages * kPage, 0};
        state = "-";
    }
    bool load(const char* text, size_t size, const char** why) {
        zt::fills<service>();
        arena.used = 0;
        scxml::Hooks h;
        h.ctx = this;
        h.on_enter = [](void* self, int, const char* st) { static_cast<service*>(self)->enter(st); };
        h.on_exit = [](void* self, int, const char*) { static_cast<service*>(self)->deadline = 0; };
        h.send = [](void* self, int, const char* ev, const char* to) { // 對方不在、或說的就是它：不用告訴誰
            const int id = static_cast<service*>(self)->id;
            const svc::Body body = zt::fill("service", self, ev);
            if (eq(to, "#z-debugd")) tell_debugd(id, ev, body);
            else if (eq(to, "#_fix")) { fix_fault(id); update_fault(id); add_fault(id); }
            else if (const int ai = find_service(to + 1); ai >= 0 && ai != id && life_in(ai, "running")) send_event(ai, ev, body); // #z-taiji
        };
        *why = "out of memory";
        chart = scxml::api().create(&arena);
        return chart && scxml::api().load(chart, text, size, &arena, id, &h, why) && has_states(chart, kStates, why);
    }
    bool loaded() const { return chart; }
    void close() { chart = nullptr; deadline = 0; }
    void start_once() {
        if (scxml::api().running(chart)) return;
        busy = true;
        scxml::api().start(chart);
        scxml::api().process(chart);
        busy = false;
    }
    void event(const char* ev) { // 外面發生的事
        if (!chart) return;
        scxml::api().post(chart, ev);
        if (busy) return;
        busy = true;
        scxml::api().process(chart);
        busy = false;
    }
    bool in(const char* st) const { return chart && eq(state, st); }
    const char* where() const { return state ? state : "-"; }

    // 外面要它做的事：記下原因，去向由圖決定
    void start() { refused = finished = false; event("cmd.start"); }
    void stop(bool done) { finished = done; event("cmd.stop"); }
    void again() { cause = Cause::Command; refused = false; event("cmd.restart"); }
    void stalled() { cause = Cause::Error; event("cmd.restart"); }
    void refuse() { cause = Cause::Error; refused = true; event("error.version"); }
    void tick() {
        if (!deadline || now() < deadline) return;
        deadline = 0;
        if (!in("inspecting")) cause = Cause::Timeout; // z-debugd 太久沒回答：照原來的故障處理
        event("timeout");
    }

  private:
    void enter(const char* st) {
        state = st;
        const Where was = show_where(g_services[id].name, st);
        zt::each_action("service", zt::On::Enter, st, nullptr, [&](const zt::Binding& b) { b.fn(this); });
        show_where(was.name, was.state);
    }
};
static service g_life[kMaxServices];

// 少一個 state，對應的動作就永遠不會執行：這種圖不能用
bool has_states(const scxml::Chart* c, const char* const* want, const char** why) {
    static char text[64];
    const auto& a = scxml::api();
    for (; *want; ++want) {
        bool found = false;
        for (int i = 0; i < a.state_count(c) && !found; ++i) found = a.state_id(c, i) && eq(a.state_id(c, i), *want);
        if (found) continue;
        size_t n = 0;
        for (const char* p = "missing state: "; *p; ++p) text[n++] = *p;
        for (const char* p = *want; *p && n < 63; ++p) text[n++] = *p;
        text[n] = 0;
        *why = text;
        return false;
    }
    return true;
}

static bool life_room(int id) { // 每份圖的記憶體只切一次：這一格換人用也一樣
    static uint64_t done = 0;
    if (done >> id & 1) return true;
    const uint64_t va = kHeapVa + uint64_t(id) * kHeapPages * kPage;
    for (uint64_t i = 0; i < kHeapPages; ++i)
        if (!new_page(g_own, va + i * kPage, R | W, nullptr, 0)) return false;
    g_life[id].init(id, va);
    done |= bit(id);
    return true;
}
bool life_open(int id) {
    if (!life_room(id)) return false;
    if (g_life[id].loaded()) return true;
    const FileInfo* f = g_external ? find_file("services/z-service.scxml") : nullptr;
    const zt::ChartText& own = builtin_chart("z-service.scxml");
    f ? life_chart(reinterpret_cast<const char*>(file_data(f)), f->size) : life_chart(own.begin, size_t(own.end - own.begin));
    return f ? g_life[id].load(reinterpret_cast<const char*>(file_data(f)), f->size, &g_why) : g_life[id].load(own.begin, size_t(own.end - own.begin), &g_why);
}
bool life_empty(int id) {
    g_life[id].close();
    if (!life_open(id)) return false;
    g_life[id].start_once(); // 空位的 on_invoke 是 true、服務表是 Off：adopt → off
    return life_in(id, "off");
}
bool life_init(bool allow_external) {
    const FileInfo* f = allow_external ? find_file("services/z-service.scxml") : nullptr;
    const zt::ChartText& own = builtin_chart("z-service.scxml");
    const char* why = nullptr;
    g_external = f;
    for (int id = 0; id < g_count; ++id) if (!life_room(id)) return false;
    for (int id = 0; id < g_count; ++id) {
        if (g_external && !g_life[id].load(reinterpret_cast<const char*>(file_data(f)), f->size, &why)) {
            Line().s("[z-init] services/z-service.scxml: ").s(why).s("; using the built-in one").end();
            g_external = false;
            id = -1; // 大家都改用內建的
            continue;
        }
        if (!g_external && !g_life[id].load(own.begin, size_t(own.end - own.begin), &why)) { g_why = why; return false; }
    }
    g_external ? life_chart(reinterpret_cast<const char*>(file_data(f)), f->size) : life_chart(own.begin, size_t(own.end - own.begin));
    if (g_external) say("[z-init] using services/z-service.scxml\n");
    return true;
}

void life_event(int id, const char* ev) { g_life[id].event(ev); }
bool life_in(int id, const char* state) { return g_life[id].in(state); }
const char* life_state(int id) { return g_life[id].where(); }

void life_start(int id, int owner, int handle) {
    entry(id).owner = uint8_t(owner);
    entry(id).handle = uint8_t(handle);
    seal(entry(id));
    g_life[id].start();
}
void life_stop(int id, bool finished) {
    if (!finished) { entry(id).owner = 0; seal(entry(id)); } // 就算現在的 state 不理 cmd.stop，之後也不會再替它啟動
    g_life[id].stop(finished);
}
void restart(int id) { g_life[id].again(); }
// 誰有權叫別人停住、繼續：只有 <need debug="1"> 的那支，而且只能送這幾個（services.cpp 的 pump 檢查過）
void life_command(int id, const char* ev) { eq(ev, "cmd.restart") ? restart(id) : life_event(id, ev); }
void life_debugd_gone(int dbg) {
    for (int id = 0; id < g_count; ++id) if (id != dbg) life_event(id, "target.gone");
}
void life_stalled(int id) { g_life[id].stalled(); }
void life_refuse(int id) { g_life[id].refuse(); }
static void stuck(int id) {
    g_last = LastFault{};
    g_last.id = id;
    g_last.stuck = true;
    life_event(id, "fault");
}
// 負責印日誌的那支卡住了：沒有故障，但有字等著而一直沒往前
void check_printer() {
    static uint32_t last = 0;
    static int still = 0; // 數看了幾次，不看時鐘：自己忙很久、整台機器被暫停時不會誤判。每 100 ms 看一次
    const int id = console_owner();
    const uint32_t at = klog().printed;
    if (id < 0 || !life_in(id, "running") || klog().taken != 1 || at == klog().count || at != last) { last = at; still = 0; return; }
    if (++still < 10) return;
    still = 0;
    stuck(id);
}
// 負責除錯的那支沒有在動：平常看不出來也沒關係，可是有服務停著等它、或它佔著序列埠給 GDB 用時，要有人發現
void check_debugd() {
    static uint32_t last = 0;
    static int still = 0;
    const int id = service_needing(kNeedDebug);
    bool matters = id >= 0 && klog().taken == 2;
    for (int i = 0; i < g_count; ++i) matters |= life_in(i, "held");
    if (id < 0 || !life_in(id, "running") || !matters || status_of(id).beats != last) { last = id < 0 ? 0 : status_of(id).beats; still = 0; return; }
    if (++still < 10) return;
    still = 0;
    stuck(id);
}
void life_tick() {
    check_printer();
    check_debugd();
    fix_tick();
    update_tick();
    add_tick();
    chart_tick();
    manage_tick();
    for (int id = 0; id < g_count; ++id) {
        if (g_services[id].device[0] && life_in(id, "waiting") && deps_ready(id)) life_event(id, "deps.ready");
        g_life[id].tick();
    }
}

// primary.services：第一次是把圖跑起來；換過備援之後再來一次也沒關係
void life_services() {
    for (int id = 0; id < g_count; ++id) {
        g_life[id].start_once();
        life_event(id, "backup.ready"); // 只有 quarantined 理它
    }
    for (int id = 0; id < g_count; ++id) {
        const uint8_t owner = entry(id).owner;
        // 沒有人要它了：叫它的人不在，或前一隻才剛記下「不要了」就死掉
        if (owner ? !life_in(owner - 1, "running") && !life_in(owner - 1, "held") : g_services[id].on_invoke) life_stop(id, false);
        Msg r; // 故障的訊息跟著前一隻不見了：服務停著，沒有人知道
        if (life_in(id, "running") && (invoke(&r, base(id) + kThread, Method::GetRegs) != Status::Ok || ThreadState(r.mr[2]) == ThreadState::Faulted)) {
            g_last = LastFault{};
            g_last.id = id;
            g_last.lost = true;
            life_event(id, "fault");
        }
        publish(id);      // 前一隻可能改了表就死掉，還沒告訴別人
        service_pump(id); // 前一隻還沒處理的
    }
}

// takeover.check：表的內容不直接相信。檢查碼不對，或停在「準備」的那一筆就是可疑的——害死前一隻的多半就是它
void check_table() {
    uint32_t suspects = 0;
    added_sync(true);
    images_apply();
    for (int id = 0; id < g_count; ++id) {
        Entry& e = entry(id);
        const bool good = sound(e);
        if (good && e.phase == Phase::None) continue;
        ++suspects;
        call(base(id) + kThread, Method::Suspend);
        const Entry old = e;
        e = Entry{};
        e.tries = good ? old.tries : 1;
        if (good) { e.restarts = old.restarts; e.owner = old.owner; e.handle = old.handle; }
        e.generation = good ? old.generation : uint32_t(now());
        const bool enough = e.tries >= 2; // 只給一次機會：再害死一隻就不碰了
        e.state = enough ? State::Abandoned : State::Quarantined;
        seal(e);
        if (!g_quiet) Line().s("[z-init] ").s(g_services[id].name).s(good ? ": was being changed when z-init died, " : ": its table entry is damaged, ").s(enough ? "giving up" : "quarantined").end();
    }
    table().quarantined = suspects;
}

} // namespace zeton::zi
