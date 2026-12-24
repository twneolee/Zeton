// Zeton z-init — 進入點、角色、接手
#include "init.h"

extern "C" void* memset(void* d, int c, size_t n) { auto* p = static_cast<volatile uint8_t*>(d); while (n--) *p++ = uint8_t(c); return d; }
extern "C" void* memcpy(void* d, const void* s, size_t n) {
    auto* a = static_cast<volatile uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    while (n--) *a++ = *b++;
    return d;
}
extern "C" [[noreturn]] void zi_spin(uint64_t) { for (;;) asm volatile(""); }

extern "C" const char zi_chart_begin[], zi_chart_end[];
asm(".section .rodata.chart, \"a\"\n .global zi_chart_begin\nzi_chart_begin:\n .incbin \"" ZI_DIR "/z-init.scxml\"\n .global zi_chart_end\nzi_chart_end:\n .byte 0\n .previous\n");

namespace zeton::zi {

const InitInfo* g_info;
int g_me = 0;
const char* g_why = "";

void say(const char* s) { print(s); board_log(s); }
void say_dec(uint64_t v) { Line l; l.d(v); l.b[l.n] = 0; say(l.b); }
Line& Line::d(uint64_t v) {
    char t[21];
    int i = 20;
    t[i] = 0;
    do t[--i] = char('0' + v % 10); while (v /= 10);
    return s(t + i);
}
Line& Line::h(uint64_t v) {
    char t[19] = "0x";
    int k = 2, sh = 60;
    while (sh && !(v >> sh & 15)) sh -= 4;
    for (; sh >= 0; sh -= 4) t[k++] = "0123456789ABCDEF"[v >> sh & 15];
    t[k] = 0;
    return s(t);
}
uint64_t ms() { return g_info->clock_hz / 1000; }

namespace {
uint32_t g_passed = 0, g_failed = 0; // 服務表準備好以前先記在自己這裡
bool g_have_table = false;

// ---- 角色 ----
alignas(16) uint8_t g_heap[32 << 10];
scxml::Arena g_arena{g_heap, sizeof g_heap, 0};
scxml::Chart* g_role;
char g_top[16], g_where[40];
Where g_doing;
bool g_busy = false;

const char* const kStates[] = {"boot", "standby", "takeover", "suspend", "check", "reclaim", "primary", "backup", "services", "supervise", "alone", nullptr};
void post(const char* ev) { scxml::api().post(g_role, ev); }     // 外面發生的事
void result(const char* ev) { scxml::api().raise(g_role, ev); } // 動作的結果：比排隊中的外部事件先處理

// 動作送事件、圖決定去向
void init_suspend() { // 它也許只是卡住：先停掉，才不會有兩個主的
    call(kInstance[1 - g_me].thread, Method::Suspend);
    table().takeovers = table().takeovers + 1;
    result("done");
}
void init_check() { check_table(); result("done"); }
void init_reclaim() {
    teardown_peer();
    if (call(kInstance[g_me].thread, Method::BindNotification, kNote) != Status::Ok) say("[z-init] WARNING: cannot take over the signals\n");
    set_tick(100000);
    if (g_info->console_irq && console_owner() < 0) take_console();
    board_init();
    result("done");
}
void init_backup() {
    if (build_peer()) return result("done");
    Line().s("[z-init] WARNING: running without a standby: ").s(g_why).end();
    result("error.peer");
}
void init_services() { life_services(); result("done"); }
void init_alone() { life_services(); }

#define INIT_ACTIONS(X) X(suspend) X(check) X(reclaim) X(backup) X(services) X(alone)
#define ROW(st) {#st, init_##st},
ZT_STATE_LIST(init, INIT_ACTIONS)

void on_enter(void*, int, const char* state) {
    static const struct { const char* state; void (*fn)(); } actions[] = {INIT_ACTIONS(ROW)};
    auto put = [](char* d, size_t cap, const char* a, const char* b) {
        size_t n = 0;
        for (; *a && n < cap - 2; ++a) d[n++] = *a;
        if (*b) d[n++] = '.';
        for (; *b && n < cap - 1; ++b) d[n++] = *b;
        d[n] = 0;
    };
    const bool top = eq(state, "takeover") || eq(state, "primary"), alone = eq(state, "boot") || eq(state, "standby");
    if (top || alone) put(g_top, sizeof g_top, state, "");
    put(g_where, sizeof g_where, g_top, top || alone ? "" : state);
    show_where(g_doing.name, g_doing.state);
    if (!top && !g_quiet) Line().s("[z-init] #").d(uint64_t(g_me)).s(" ").s(g_where).end();
    for (const auto& a : actions) if (eq(a.state, state)) a.fn();
}
bool role_load(const char* text, size_t size) {
    scxml::Hooks h;
    h.on_enter = on_enter;
    g_arena.used = 0;
    g_why = "out of memory";
    g_role = scxml::api().create(&g_arena);
    return g_role && scxml::api().load(g_role, text, size, &g_arena, 0, &h, &g_why) && has_states(g_role, kStates, &g_why);
}
// 換過的圖只有開機的第一隻會用；備的一律用內建的。不然一張壞圖會先後害死兩隻
bool role_init(bool first) {
    const FileInfo* f = first ? find_file("services/z-init.scxml") : nullptr;
    const bool external = f && role_load(reinterpret_cast<const char*>(file_data(f)), f->size);
    if (external) say("[z-init] using services/z-init.scxml\n");
    else {
        if (f) Line().s("[z-init] services/z-init.scxml: ").s(g_why).s("; using the built-in one").end();
        if (!role_load(zi_chart_begin, size_t(zi_chart_end - zi_chart_begin))) return false;
    }
    scxml::api().start(g_role);
    return true;
}

// 所有共用的東西切自這幾塊，只切一次；之後重啟、接手都只用固定的格子
bool carve() {
    uint32_t from = 0;
    unsigned best = 0;
    for (uint32_t i = 0; i < g_info->untyped_count; ++i) {
        const auto& u = g_info->untyped[i];
        if (!u.device && u.size_bits > best) { best = u.size_bits; from = u.slot; }
    }
    const Space s{0, from, 0, 0};
    bool ok = make(s, Type::Untyped, kInstanceBits, kInstance[1].ut) && make(s, Type::Untyped, 21, kSharedUt);
    for (int i = 0; ok && i < kMaxServices; ++i) ok = make(s, Type::Untyped, kServiceBits, base(i) + kUt);
    const Space shared{0, kSharedUt, 0, 0};
    return ok && make(shared, Type::Thread, 0, kInstance[1].thread) && make(shared, Type::Thread, 0, kSpareThread) && make(shared, Type::Frame, 12, kTablePage);
}

bool share_table() {
    if (!map_copy(g_own, 0, kTablePage, kTableVa, R | W) || !map_copy(g_own, 0, abi::kSlotKlog, kKlogCtlVa, R | W)) return false;
    g_have_table = true;
    return true;
}
bool map_outside() {
    for (uint32_t id = 0; id < uint32_t(g_count); ++id)
        for (uint32_t i = 0; i < 4; ++i)
            if (!map_copy(g_own, 0, kOutside + id * 4 + i, kOutsideVa + id * 0x10000 + i * kPage, R | W)) return false;
    return true;
}

[[noreturn]] void supervise() {
    accept();
    set_tick(100000);
    board_draw(true);
    for (;;) step();
}

[[noreturn]] void give_up(const char* what) {
    Line().s("[z-init] #").d(uint64_t(g_me)).s(" ").s(what).s(": ").s(g_why).end();
    for (;;) call(kInstance[g_me].thread, Method::Suspend);
}

[[noreturn]] void first() {
    print("[z-init] hello from user space\n");
    if (g_info->magic != abi::kInitInfoMagic) { g_why = "bad magic"; give_up("InitInfo"); }
    self_test();
    if (!space_init() || !carve() || !lib_create() || !map_lib(g_own, 0) || !share_table()) give_up("cannot start");
    table_reset();
    table().passed = g_passed;
    table().failed = g_failed;
    read_services();
    services_init();
    if (!map_outside() || call(kInstance[g_me].thread, Method::BindNotification, kNote) != Status::Ok) give_up("cannot start");
    if (!role_init(true) || !life_init(true)) give_up("built-in statechart");
    set_tick(100000);
    console_init();
    board_init();
    role("role.primary"); // → backup → services → supervise
    supervise();
}

const char* peer_where() { // 它死在哪裡：最後寫下來的。對方可能寫壞了，所以抄出來
    static char t[64];
    for (size_t i = 0; i < sizeof t; ++i) { const char c = static_cast<const volatile char*>(table().where[1 - g_me])[i]; t[i] = c >= ' ' && c < 127 ? c : 0; }
    t[63] = 0;
    return t;
}

// 備的：每 100 ms 醒來看主的有沒有在跳。回來就是主的不行了
void watch() {
    const int peer = 1 - g_me;
    const uint32_t me = kInstance[g_me].thread;
    if (call(me, Method::BindNotification, kPeerNote) != Status::Ok) { g_why = "cannot bind the timer"; give_up("standby"); }
    // 核心建立的第一隻沒有人負責它的故障：替它設好。它正在等我起來，停一下沒關係
    const uint32_t other = kInstance[peer].thread;
    if (!table().takeovers) {
        call(other, Method::Suspend);
        call(other, Method::Configure, kSelf, kInstance[peer].space, kPeerEp);
        call(other, Method::Resume);
    }
    uint64_t seen = 0;
    int still = 0;
    heartbeat();
    call(me, Method::SetTimer, now() + 100 * ms(), 1);
    uint64_t counted = now();
    bool hit = false;
    for (;;) {
        Msg m;
        if (ipc(Op::Recv, kPeerEp, m) != Status::Ok) continue;
        if (uint32_t(m.tag >> 32) == abi::kLabelFault) {
            if (!g_quiet) Line().s("[z-init] the primary faulted in ").s(peer_where()).s(": kind ").d(m.mr[0]).s(" addr=").h(m.mr[2]).s(" pc=").h(m.mr[1]).end();
            return role("peer.fault");
        }
        heartbeat();
        // 數「醒來幾次都沒看到它動」，不看時鐘：整台機器被暫停（筆電睡著、模擬器停住）時不會誤判
        if (now() - counted >= 100 * ms()) {
            counted = now();
            const uint64_t b = table().beat[peer];
            still = b == seen ? still + 1 : 0;
            seen = b;
        }
        if (still >= 5) {
            Msg r; // 停在哪裡：查的時候只有這個線索
            invoke(&r, other, Method::GetRegs);
            if (!g_quiet || !hit) Line().s("[z-init] the primary is stuck in ").s(peer_where()).s(", pc=").h(r.mr[0]).s(" state=").d(r.mr[2]).end();
            return role("peer.stalled");
        }
        uint64_t next = 100 * ms();
        if (!hit && (table().inject || table().storm_left)) next = (table().seed % 3000 + 100) * (ms() / 1000);
        call(me, Method::SetTimer, now() + next, 1);
        if (!hit) hit = standby_hook();
    }
}

[[noreturn]] void second() {
    if (!space_init() || !map_lib(g_own, 0) || !share_table()) give_up("standby cannot start");
    g_quiet = table().storm_left;
    g_have_told = true;
    read_services();
    // 接手以後要用的現在就準備好：真的要接手時，能失敗的事越少越好
    if (!map_outside() || !role_init(false) || !life_init(false)) give_up("standby cannot start");
    role("role.standby");
    watch(); // 回來時已經走完 takeover → primary
    supervise();
}
} // namespace

void role(const char* ev) {
    post(ev);
    if (g_busy) return;
    g_busy = true;
    scxml::api().process(g_role);
    g_busy = false;
}
bool role_in(const char* state) { return scxml::api().is(g_role, state); }
Where show_where(const char* name, const char* state) {
    const Where was = g_doing;
    g_doing = {name, state};
    char* d = table().where[g_me];
    size_t n = 0;
    auto add = [&](const char* s) { for (; *s && n < 62; ++s) d[n++] = *s; };
    add(g_where);
    if (name) { add(" ("); add(name); add("."); add(state); add(")"); }
    d[n] = 0;
    return was;
}

void check(const char* name, bool good) {
    if (g_have_table) { g_passed = table().passed; g_failed = table().failed; }
    good ? ++g_passed : ++g_failed;
    if (g_have_table) { table().passed = g_passed; table().failed = g_failed; }
    Line().s(good ? "ok " : "not ok ").d(g_passed + g_failed).s(" - ").s(name).end();
}
int failures() { return int(g_have_table ? table().failed : g_failed); }

} // namespace zeton::zi

// 參數：InitInfo 的位址。最低的位元 = 不是核心啟動的（另一隻建立的），下一個 = 第幾隻
extern "C" [[noreturn]] void zeton_main(uint64_t arg) {
    using namespace zeton::zi;
    g_info = reinterpret_cast<const InitInfo*>(arg & ~0xFFFull);
    g_me = int(arg >> 1 & 1);
    if (arg & 1) second();
    first();
}
