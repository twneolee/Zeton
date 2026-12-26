// Zeton z-init — 進入點、開機、備援的看守。之後做什麼由角色的圖決定（init.cpp）
#include "init.h"

extern "C" void* memset(void* d, int c, size_t n) { auto* p = static_cast<volatile uint8_t*>(d); while (n--) *p++ = uint8_t(c); return d; }
extern "C" void* memcpy(void* d, const void* s, size_t n) {
    auto* a = static_cast<volatile uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    while (n--) *a++ = *b++;
    return d;
}
extern "C" [[noreturn]] void zi_spin(uint64_t) { for (;;) asm volatile(""); }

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
uint32_t biggest_ram() {
    uint32_t from = 0;
    unsigned best = 0;
    for (uint32_t i = 0; i < g_info->untyped_count; ++i) {
        const auto& u = g_info->untyped[i];
        if (!u.device && u.size_bits > best) { best = u.size_bits; from = u.slot; }
    }
    return from;
}
uint64_t ms() { return g_info->clock_hz / 1000; }

namespace {
uint32_t g_passed = 0, g_failed = 0; // 服務表準備好以前先記在自己這裡
bool g_have_table = false;

// 所有共用的東西切自這幾塊，只切一次；之後重啟、接手都只用固定的格子
bool carve() {
    const Space s{0, biggest_ram(), 0, 0};
    bool ok = make(s, Type::Untyped, kInstanceBits, kInstance[1].ut) && make(s, Type::Untyped, 22, kSharedUt);
    const Space shared{0, kSharedUt, 0, 0};
    for (uint32_t i = 0; ok && i < kWhereCount; ++i) ok = make(shared, Type::Frame, 12, kWherePages + i);
    for (uint32_t i = 0; ok && i < kBoardPages; ++i) ok = make(shared, Type::Frame, 12, kBoard + i) && make(shared, Type::Frame, 12, kPane + i);
    ok = ok && make(shared, Type::Frame, 12, kImageTable) && make(shared, Type::Frame, 12, kLinksPage) && make(shared, Type::Frame, 12, kAddedPage);
    for (uint32_t i = 0; ok && i < kPicturePages + kInitStatusPages; ++i) ok = make(shared, Type::Frame, 12, kPicture + i);
#ifndef ZETON_RELEASE
    for (uint32_t i = 0; ok && i < kMessagesPages; ++i) ok = make(shared, Type::Frame, 12, kMessages + i);
#endif
    for (uint32_t i = 0; ok && i < kDevicePageCount; ++i) ok = make(shared, Type::Frame, 12, kDevicePages + i);
    for (uint32_t i = 0; ok && i < kScenePages; ++i) ok = make(shared, Type::Frame, 12, kScenePage + i);
    for (uint32_t i = 0; ok && i < kTablePages; ++i) ok = make(shared, Type::Frame, 12, kTablePage + i);
    for (uint32_t i = 0; ok && i < svc::kStagePages; ++i) ok = make(shared, Type::Frame, 12, kStage + i);
    static_assert(kMaxServices * kSlotsPer * 4 <= kWhereCount * kPage);
    return ok && make(shared, Type::Thread, 0, kInstance[1].thread) && make(shared, Type::Thread, 0, kSpareThread);
}

bool share_table() {
    if (!map_copy(g_own, 0, abi::kSlotKlog, kKlogCtlVa, R | W)) return false;
    if (!devices_map() || !images_map() || !links_map() || !added_map() || !picture_map() || !messages_map()) return false;
    for (uint32_t i = 0; i < kTablePages; ++i) if (!map_copy(g_own, 0, kTablePage + i, kTableVa + i * kPage, R | W)) return false;
    for (uint32_t i = 0; i < kScenePages; ++i) if (!map_copy(g_own, 0, kScenePage + i, kSceneVa + i * kPage, R | W)) return false;
    for (uint32_t i = 0; i < svc::kStagePages; ++i)
        if (!map_copy(g_own, 0, kStage + i, kStageVa + i * kPage, R)) return false;
    for (uint32_t i = 1; i < abi::kKlogPages; ++i)
        if (!map_copy(g_own, 0, abi::kSlotKlog + i, kKlogTextVa + (i - 1) * kPage, R)) return false;
    for (uint32_t i = 0; i < kWhereCount; ++i)
        if (!map_copy(g_own, 0, kWherePages + i, kWhereVa + i * kPage, R | W)) return false;
    g_have_table = true;
    return board_map();
}
bool map_outside() {
    for (int id = 0; id < g_count; ++id) if (!service_mine(id)) return false;
    return true;
}

[[noreturn]] void supervise() {
    accept();
    set_tick(100000);
    board_draw();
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
    if (g_info->log_boot) {
        table().reboot_at = now() + 20 * g_info->clock_hz;
        say("[log] this boot collects a log: restarting in 20 s\n");
    }
    read_services();
    services_init();
    if (!map_outside() || call(kInstance[g_me].thread, Method::BindNotification, kNote) != Status::Ok) give_up("cannot start");
    if (!role_init(true) || !life_init(true) || !screen_init() || !fix_init() || !update_init() || !add_init()) give_up("built-in statechart");
    set_tick(100000);
    console_init();
    screen_start();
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
        added_sync(false);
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
    if (!map_outside() || !role_init(false) || !life_init(false) || !screen_init() || !fix_init() || !update_init() || !add_init()) give_up("standby cannot start");
    added_sync(false);
    role("role.standby");
    watch(); // 回來時已經走完 takeover → primary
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
