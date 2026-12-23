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
alignas(16) uint8_t g_heap[24 << 10];
scxml::Arena g_arena{g_heap, sizeof g_heap, 0};
scxml::Chart* g_role;

void on_enter(void*, int, const char* state) { if (!g_quiet) Line().s("[z-init] #").d(uint64_t(g_me)).s(" ").s(state).end(); }
bool role_init() {
    scxml::Hooks h;
    h.on_enter = [](void* c, int i, const char* st) { if (!eq(st, "boot")) on_enter(c, i, st); };
    g_role = scxml::api().create(&g_arena);
    if (!g_role || !scxml::api().load(g_role, zi_chart_begin, size_t(zi_chart_end - zi_chart_begin), &g_arena, 0, &h, &g_why)) return false;
    scxml::api().start(g_role);
    return true;
}
void role(const char* ev) {
    scxml::api().post(g_role, ev);
    scxml::api().process(g_role);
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
    bool ok = make(s, Type::Untyped, kInstanceBits, kInstance[1].ut) && make(s, Type::Untyped, 20, kSharedUt);
    for (int i = 0; ok && i < kMaxServices; ++i) ok = make(s, Type::Untyped, kServiceBits, base(i) + kUt);
    const Space shared{0, kSharedUt, 0, 0};
    return ok && make(shared, Type::Thread, 0, kInstance[1].thread) && make(shared, Type::Thread, 0, kSpareThread) && make(shared, Type::Frame, 12, kTablePage);
}

bool share_table() {
    if (!map_copy(g_own, 0, kTablePage, kTableVa, R | W)) return false;
    g_have_table = true;
    return true;
}
bool map_outside() {
    for (uint32_t id = 0; id < uint32_t(g_count); ++id)
        for (uint32_t i = 0; i < 4; ++i)
            if (!map_copy(g_own, 0, kOutside + id * 4 + i, kOutsideVa + id * 0x10000 + i * kPage, R | W)) return false;
    return true;
}
bool bind_main() {
    return call(kInstance[g_me].thread, Method::BindNotification, kNote) == Status::Ok;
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
    if (!role_init()) give_up("z-init.scxml");
    table_reset();
    table().passed = g_passed;
    table().failed = g_failed;
    read_services();
    services_init();
    if (!map_outside() || !bind_main()) give_up("cannot start");
    set_tick(100000);
    if (!build_peer()) Line().s("[z-init] WARNING: running without a standby: ").s(g_why).end();
    role("first");
    console_init();
    board_init();
    for (int id = 0; id < g_count; ++id)
        if (!g_services[id].on_invoke && g_services[id].elf) start_service(id);
    supervise();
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
            if (!g_quiet) Line().s("[z-init] the primary faulted: kind ").d(m.mr[0]).s(" addr=").h(m.mr[2]).s(" pc=").h(m.mr[1]).end();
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
            if (!g_quiet || !hit) Line().s("[z-init] the primary is stuck, pc=").h(r.mr[0]).s(" state=").d(r.mr[2]).end();
            return role("peer.stuck");
        }
        uint64_t next = 100 * ms();
        if (!hit && (table().inject || table().storm_left)) next = (table().seed % 3000 + 100) * (ms() / 1000);
        call(me, Method::SetTimer, now() + next, 1);
        if (!hit) hit = standby_hook();
    }
}

[[noreturn]] void second() {
    if (!space_init() || !map_lib(g_own, 0) || !share_table()) give_up("standby cannot start");
    if (!role_init()) give_up("z-init.scxml");
    g_quiet = table().storm_left;
    g_have_told = true;
    read_services();
    if (!map_outside()) give_up("standby cannot start");
    role("second");
    watch();

    // ---- 接手 ----
    const uint32_t other = kInstance[1 - g_me].thread;
    call(other, Method::Suspend);                 // 它也許只是卡住：先停掉，才不會有兩個主的
    table().takeovers = table().takeovers + 1;
    call(other, Method::BindNotification, 0);
    if (!bind_main()) give_up("takeover");
    adopt_services();
    if (!build_peer()) Line().s("[z-init] WARNING: running without a standby: ").s(g_why).end();
    role("done");
    set_tick(100000);
    if (g_info->console_irq) take_console();
    board_init();
    rebuild_quarantined();
    supervise();
}
} // namespace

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
