// Zeton z-init — 每支服務的一生：每支各跑一份 z-service.scxml（設計 §10.8）
//
// 圖決定「接下來做什麼」，這裡只補每個 state 要做的事，做完把結果送成事件。
// 圖的位置不是事實，服務表才是：每次改變都先寫服務表，接手的 z-init 從 adopt 照表重新判斷。
#include "init.h"

extern "C" const char zi_life_begin[], zi_life_end[];
asm(".section .rodata.life, \"a\"\n .global zi_life_begin\nzi_life_begin:\n .incbin \"" ZI_DIR "/z-service.scxml\"\n .global zi_life_end\nzi_life_end:\n .byte 0\n .previous\n");

namespace zeton::zi {

namespace {
constexpr uint64_t kHeapVa = 0x2C000000, kHeapPages = 8; // 每份圖 32 KB，用到才切
enum class Cause : uint8_t { None, Command, Fault, Timeout, Error };

struct Life {
    scxml::Chart* chart;
    scxml::Arena arena;
    const char* state;      // 目前在哪個 state（圖上的 id）
    uint64_t deadline;      // 0 = 沒有；離開 state 就取消
    bool busy;              // 正在走這張圖：動作送出的事件只排隊
    Cause cause;            // 為什麼要停下來
    bool refused, finished; // 這個檔不能用；它自己走到 <final>
} g_life[kMaxServices];

const char* const kStates[] = {"adopt", "off", "waiting", "starting", "running", "inspecting", "held", "stopping", "retiring", "quarantined", "gave_up", nullptr};
bool g_external = false; // 用開機檔換的那份

Entry& entry(int id) { return table().e[id]; }
void post(int id, const char* ev) { scxml::api().post(g_life[id].chart, ev); }     // 外面發生的事
void result(int id, const char* ev) { scxml::api().raise(g_life[id].chart, ev); } // 動作的結果：比排隊中的外部事件先處理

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

// ---- 每個 state 要做的事 ----
void service_adopt(int id) {
    const Entry& e = entry(id);
    switch (e.state) {
    case State::Quarantined: return result(id, "table.suspect");
    case State::Abandoned:
    case State::Refused: g_life[id].refused = e.state == State::Refused; return result(id, "table.gave_up");
    case State::Off: return result(id, g_services[id].on_invoke && !e.owner ? "table.off" : "table.new");
    default: return result(id, "table.running");
    }
}
bool deps_ready(int id) { // after 只決定順序：等過一次就好，之後對方當掉不影響它
    for (int i = 0; i < g_count; ++i)
        if (g_services[id].after >> i & 1 && entry(i).state != State::Running && entry(i).state != State::Held) return false;
    return true;
}
void service_waiting(int id) {
    if (g_services[id].elf) {
        if (deps_ready(id)) result(id, "deps.ready"); // 還沒：等別人跑起來時再看（running）
        return;
    }
    if (!entry(id).owner) return; // 一直等，不算故障
    leave_owner(id, svc::RingOp::InvokeError);
    result(id, "cmd.stop");
}
void service_starting(int id) {
    Life& l = g_life[id];
    if (g_services[id].on_invoke && !entry(id).owner) return result(id, "cmd.stop"); // 叫它的人已經走了
    begin(id, Phase::Start);
    if (table().poison == uint32_t(id) + 1) *reinterpret_cast<volatile int*>(g_info->magic - abi::kInitInfoMagic) = 1; // 測試：這支服務會害死 z-init
    if (table().unbuildable == uint32_t(id) + 1) g_why = "told to fail"; // 測試：一直啟動失敗
    else if (service_build(id, &l.refused)) {
        finish(id, State::Starting);
        l.deadline = now() + 5 * g_info->clock_hz;
        return;
    }
    Line().s("[z-init] ").s(g_services[id].name).s(l.refused ? ": refused, " : ": cannot start, ").s(g_why).end();
    l.cause = Cause::Error;
    result(id, "error.start");
}
void service_running(int id) {
    if (entry(id).state != State::Running) {
        entry(id).state = State::Running;
        seal(entry(id));
    }
    publish(id);
    for (int i = 0; i < g_count; ++i)
        if (g_services[i].after >> id & 1 && life_in(i, "waiting") && deps_ready(i)) life_event(i, "deps.ready");
}
void service_inspecting(int id) { // 還沒有 z-debugd：自己看完就往下走
    if (g_last.id == id && g_last.stop) { g_last.stop = false; return result(id, "debug.hold"); }
    if (!g_quiet) report_fault(id);
    g_life[id].cause = Cause::Fault;
    result(id, "debug.done");
}
void service_held(int id) {
    entry(id).state = State::Held;
    seal(entry(id));
}
void service_stopping(int id) {
    Life& l = g_life[id];
    stop_children(id);
    begin(id, Phase::Stop); // 接著的 starting 才寫「完成」：中間死掉的話，接手的人看得出做到一半
    publish(id);
    service_teardown(id);
    Entry& e = entry(id);
    const char* next = "done";
    if (l.cause == Cause::Command) e.faults = 0;
    else {
        if (l.cause == Cause::Fault || l.cause == Cause::Timeout || l.cause == Cause::Error) {
            const uint64_t t = now();
            if (!e.faults || t - e.window > 30 * g_info->clock_hz) { e.window = t; e.faults = 0; }
            if (++e.faults > 3) next = "limit";
        }
        if (l.refused) next = "error.refused"; // 再試也一樣
        if (eq(next, "done")) ++e.restarts;
    }
    if (l.cause == Cause::Timeout && !g_quiet) Line().s("[z-init] ").s(g_services[id].name).s(": not ready within 5 s").end();
    if (eq(next, "limit")) Line().s("[z-init] ").s(g_services[id].name).s(": faulted 4 times in 30 s, giving up").end();
    seal(e);
    l.cause = Cause::None;
    result(id, next);
}
void service_retiring(int id) {
    Life& l = g_life[id];
    stop_children(id);
    begin(id, Phase::Stop);
    service_teardown(id);
    if (l.finished) leave_owner(id, svc::RingOp::InvokeDone);
    l.finished = false;
    entry(id).owner = 0;
    finish(id, State::Off);
    publish(id);
    result(id, "done");
}
void service_quarantined(int id) { call(base(id) + kThread, Method::Suspend); publish(id); }
void service_gave_up(int id) {
    stop_children(id);
    service_teardown(id);
    leave_owner(id, svc::RingOp::InvokeError);
    finish(id, g_life[id].refused ? State::Refused : State::Abandoned);
    g_life[id].refused = false;
    publish(id);
}

#define SERVICE_ACTIONS(X) X(adopt) X(waiting) X(starting) X(running) X(inspecting) X(held) X(stopping) X(retiring) X(quarantined) X(gave_up)
#define ROW(st) {#st, service_##st},
ZT_STATE_LIST(service, SERVICE_ACTIONS)

void on_enter(void* ctx, int, const char* state) {
    static const struct { const char* state; void (*fn)(int); } actions[] = {SERVICE_ACTIONS(ROW)};
    const int id = int(reinterpret_cast<intptr_t>(ctx));
    g_life[id].state = state;
    const Where was = show_where(g_services[id].name, state);
    for (const auto& a : actions) if (eq(a.state, state)) a.fn(id);
    show_where(was.name, was.state);
}
void on_exit(void* ctx, int, const char*) { g_life[int(reinterpret_cast<intptr_t>(ctx))].deadline = 0; }

bool load(int id, const char* text, size_t size, const char** why) {
    Life& l = g_life[id];
    l.arena.used = 0;
    scxml::Hooks h;
    h.ctx = reinterpret_cast<void*>(intptr_t(id));
    h.on_enter = on_enter;
    h.on_exit = on_exit;
    *why = "out of memory";
    l.chart = scxml::api().create(&l.arena);
    return l.chart && scxml::api().load(l.chart, text, size, &l.arena, id, &h, why) && has_states(l.chart, kStates, why);
}
} // namespace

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

bool life_init(bool allow_external) {
    const FileInfo* f = allow_external ? find_file("services/z-service.scxml") : nullptr;
    const char* why = nullptr;
    g_external = f;
    for (int id = 0; id < g_count; ++id) {
        const uint64_t va = kHeapVa + uint64_t(id) * kHeapPages * kPage;
        for (uint64_t i = 0; i < kHeapPages; ++i)
            if (!new_page(g_own, va + i * kPage, R | W, nullptr, 0)) return false;
        g_life[id].arena = scxml::Arena{reinterpret_cast<uint8_t*>(va), kHeapPages * kPage, 0};
        g_life[id].state = "-";
    }
    for (int id = 0; id < g_count; ++id) {
        if (g_external && !load(id, reinterpret_cast<const char*>(file_data(f)), f->size, &why)) {
            Line().s("[z-init] services/z-service.scxml: ").s(why).s("; using the built-in one").end();
            g_external = false;
            id = -1; // 大家都改用內建的
            continue;
        }
        if (!g_external && !load(id, zi_life_begin, size_t(zi_life_end - zi_life_begin), &why)) { g_why = why; return false; }
    }
    if (g_external) say("[z-init] using services/z-service.scxml\n");
    return true;
}

void life_event(int id, const char* ev) {
    Life& l = g_life[id];
    if (!l.chart) return;
    post(id, ev);
    if (l.busy) return;
    l.busy = true;
    scxml::api().process(l.chart);
    l.busy = false;
}
bool life_in(int id, const char* state) { return g_life[id].chart && eq(g_life[id].state, state); }
const char* life_state(int id) { return g_life[id].state ? g_life[id].state : "-"; }

void life_start(int id, int owner, int handle) {
    entry(id).owner = uint8_t(owner);
    entry(id).handle = uint8_t(handle);
    seal(entry(id));
    g_life[id].refused = g_life[id].finished = false;
    life_event(id, "cmd.start");
}
void life_stop(int id, bool finished) {
    g_life[id].finished = finished;
    if (!finished) { entry(id).owner = 0; seal(entry(id)); } // 就算現在的 state 不理 cmd.stop，之後也不會再替它啟動
    life_event(id, "cmd.stop");
}
void restart(int id) {
    g_life[id].cause = Cause::Command;
    g_life[id].refused = false;
    life_event(id, "cmd.restart");
}
void life_refuse(int id) {
    g_life[id].cause = Cause::Error;
    g_life[id].refused = true;
    life_event(id, "error.version");
}
// 負責印日誌的那支卡住了：沒有故障，但有字等著而一直沒往前
void check_printer() {
    static uint32_t last = 0;
    static int still = 0; // 數看了幾次，不看時鐘：自己忙很久、整台機器被暫停時不會誤判。每 100 ms 看一次
    const int id = console_owner();
    const uint32_t at = klog().printed;
    if (id < 0 || !life_in(id, "running") || !klog().taken || at == klog().count || at != last) { last = at; still = 0; return; }
    if (++still < 10) return;
    still = 0;
    g_last = LastFault{};
    g_last.id = id;
    g_last.stuck = true;
    life_event(id, "fault");
}
void life_tick() {
    check_printer();
    for (int id = 0; id < g_count; ++id) {
        Life& l = g_life[id];
        if (!l.deadline || now() < l.deadline) continue;
        l.deadline = 0;
        l.cause = Cause::Timeout;
        life_event(id, "timeout");
    }
}

// primary.services：第一次是把圖跑起來；換過備援之後再來一次也沒關係
void life_services() {
    for (int id = 0; id < g_count; ++id) {
        Life& l = g_life[id];
        if (!scxml::api().running(l.chart)) {
            l.busy = true;
            scxml::api().start(l.chart);
            scxml::api().process(l.chart);
            l.busy = false;
        }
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
