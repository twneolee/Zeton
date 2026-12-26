// Zeton libs/service — 服務的主迴圈（用法見 zeton/service.h）
//
//   等訊號 → 從事件通道取出事件 → 推動狀態圖 → 更新狀態頁
// 每支服務編一份（名稱、版本由建置給），直譯器用 z-init 映射進來的那一份。
#include <stddef.h>
#include <zeton/flowchart.h>
#include <zeton/names.h>
#include <zeton/scxml/api.h>
#include <zeton/service.h>
#include <zeton/service_abi.h>
#include <zeton/sys.h>

using namespace zeton;
using scxml::Arena, scxml::Chart, scxml::Trace;
using svc::Body, svc::RingOp, svc::Stop;

extern "C" const zt::ChartText __start_zt_charts[], __stop_zt_charts[];
extern "C" [[gnu::weak]] const zt::Object __start_zt_objects[], __stop_zt_objects[];

extern "C" void* memset(void* d, int c, size_t n) { auto* p = static_cast<volatile uint8_t*>(d); while (n--) *p++ = uint8_t(c); return d; }
extern "C" void* memcpy(void* d, const void* s, size_t n) {
    auto* a = static_cast<volatile uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    while (n--) *a++ = *b++;
    return d;
}

#ifndef ZT_INTERPRETER // 測試用：故意做一支介面版本不合的
#define ZT_INTERPRETER scxml::kApiVersion
#endif
[[gnu::section(".zeton.service"), gnu::used, gnu::retain]] constinit const svc::ServiceInfo kInfo = {
    svc::kInfoMagic, svc::kAbiVersion, svc::kRingVersion, ZT_INTERPRETER, 0, ZT_SERVICE_NAME, ZT_SERVICE_VERSION};
#ifdef ZT_MANIFEST // 不在開機清單裡的服務：要哪些權限，用 add 加入時給使用者看
asm(".section .zeton.manifest, \"a\"\n .incbin \"" ZT_MANIFEST "\"\n .previous\n");
#endif
#ifdef ZT_MESSAGES // 自己會送的 event 長什麼樣子（zeton/message_table.h）；出貨版沒有
asm(".section .zeton.messages, \"a\"\n .incbin \"" ZT_MESSAGES "\"\n .previous\n");
#endif

namespace {
const svc::Boot& g_boot = *reinterpret_cast<const svc::Boot*>(svc::kBootVa);
svc::Status& g_status = *reinterpret_cast<svc::Status*>(svc::kStatusVa);
const volatile svc::Debug& g_debug = *reinterpret_cast<const volatile svc::Debug*>(svc::kDebugVa);
svc::EventRing& g_in = *reinterpret_cast<svc::EventRing*>(svc::kInVa);
svc::EventRing& g_out = *reinterpret_cast<svc::EventRing*>(svc::kOutVa);
svc::EventRing& from_peer(uint32_t k) { return *reinterpret_cast<svc::EventRing*>(svc::kPeerVa + k * 0x2000); }
svc::EventRing& to_peer(uint32_t k) { return *reinterpret_cast<svc::EventRing*>(svc::kPeerVa + k * 0x2000 + 0x1000); }
svc::Flight& g_flight = *reinterpret_cast<svc::Flight*>(svc::kFlightVa);
uint32_t peers() { return g_boot.peer_count <= svc::kMaxPeers ? g_boot.peer_count : 0; }
uint32_t g_seen[svc::kMaxPeers]; // 上次看到的 Debug::peers

bool eq(const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }
template <size_t N> void put(char (&d)[N], const char* s) {
    size_t i = 0;
    for (; s && s[i] && i < N - 1; ++i) d[i] = s[i];
    d[i] = 0;
}

// ---- 飛行紀錄：死了還在，重啟後接著寫 ----
void fly(uint8_t type, int chart, uint16_t a, uint16_t b, const char* text, const Body& body = {}) {
    uint32_t len = 0;
    while (text && text[len] && len < 56) ++len;
    svc::FlightRec r{type, uint8_t(chart), uint8_t(len), body.size, a, b, sys::now()};
    const uint64_t at = g_flight.head, more = sizeof r + (len + 7) / 8 * 8, end = at + more + (body.size + 7u) / 8 * 8;
    g_flight.reserve = end;
    svc::fence();
    auto put8 = [&](uint64_t o, uint8_t v) { *const_cast<volatile uint8_t*>(&g_flight.data[(at + o) % svc::Flight::kBytes]) = v; };
    for (uint32_t i = 0; i < sizeof r; ++i) put8(i, reinterpret_cast<const uint8_t*>(&r)[i]);
    for (uint32_t i = 0; i < len; ++i) put8(sizeof r + i, uint8_t(text[i]));
    for (uint32_t i = 0; i < body.size; ++i) put8(more + i, body.b[i]);
    svc::fence();
    g_flight.head = end;
}

void (*g_poll)() = nullptr;
bool (*g_take)(const char* ev, const Body& body) = nullptr; // z-init 來的事件先給它看（zt::on_message）
zt::Sent (*g_route)(int from, const char* target, const char* ev, const Body& body) = nullptr; // 圖上自訂的對象（zt::on_send）
uint64_t g_poll_every = 0, g_poll_at = 0;
const char* g_entering = nullptr;          // 正在執行哪個 state 的動作（zt::timeout）

// ---- 一張圖一個 session：0 是主圖，其他是 <invoke type="scxml"> 的子圖 ----
#ifndef ZT_SESSIONS // 除了主圖，最多同時幾份（CMakeLists.txt 的 SESSIONS）
#define ZT_SESSIONS 2
#endif
constexpr int kSessions = 1 + ZT_SESSIONS;
constexpr size_t kMainHeap = 64 << 10, kSubHeap = 24 << 10;
alignas(16) uint8_t g_heap[kMainHeap + ZT_SESSIONS * kSubHeap];
struct Session {
    Chart* chart;       // nullptr = 沒在用
    Arena arena;
    const char* id;     // 父圖裡 <invoke> 的 id
    int8_t parent;
    void* self;         // 這張圖的 class 的物件（動作都是它的成員）
    int64_t key;        // 這一份的號碼（zt::open）；-1 = 沒有
    int8_t peer;        // 這一份照顧的往來對象（#_peer）；-1 = 沒有
    uint64_t timeout_at; // 0 = 沒有在等（zt::timeout）
    const char* timeout_state;
} g_s[kSessions];

// 請 z-init 啟動的服務
struct Remote { const char* id; int8_t owner; bool used; } g_remote[8];

// 直譯器的佇列只存指標，所以從外面來的事件名稱要留一份：佇列最多 32 個，加上正在處理的
char g_names[48][64];
struct Origin { Body body; int8_t peer = -1; } g_origin[48], g_now; // 每個事件從哪來、帶的內容；g_now = 正在處理的
unsigned g_name = 0;
const char* keep(const char* prefix, const char* s) {
    g_origin[g_name % 48] = {};
    char(&d)[64] = g_names[g_name++ % 48];
    size_t n = 0;
    for (; *prefix && n < 63; ++prefix) d[n++] = *prefix;
    for (; *s && n < 63; ++s) d[n++] = *s;
    d[n] = 0;
    return d;
}
void post_to(int s, const char* prefix, const char* ev, const Body& body = {}) {
    if (!g_s[s].chart) return;
    const char* n = keep(prefix, ev);
    g_origin[(g_name - 1) % 48].body = body;
    scxml::api().post(g_s[s].chart, n);
}
// 動作的結果、框架在走圖的途中發現的錯誤：內部佇列，比排隊中的外部事件先處理。
// 名稱另外放：在這裡繞圈的時候，前面 g_names 裡可能還有排隊中的
char g_results[kSessions][34][64];
unsigned g_result[kSessions];
int g_acting = -1; // 正在執行哪一張圖的動作
void raise_to(int s, const char* prefix, const char* ev) {
    char(&d)[64] = g_results[s][g_result[s]++ % 34];
    size_t n = 0;
    for (; *prefix && n < 63; ++prefix) d[n++] = *prefix;
    for (; *ev && n < 63; ++ev) d[n++] = *ev;
    d[n] = 0;
    if (g_s[s].chart) scxml::api().raise(g_s[s].chart, d);
}
void post_from(int8_t peer, const Body& body, const char* prefix, const char* ev) {
    const char* n = keep(prefix, ev);
    g_origin[(g_name - 1) % 48] = {body, peer};
    // 照顧它的那幾份；event 有 key 的再看號碼。都沒有才給主圖
    const auto* m = *prefix ? nullptr : svc::find_message(msg::kDefs, ev);
    const int64_t key = m && m->key >= 0 ? int64_t(svc::field_value(m->field[m->key], body.b)) : -1;
    bool taken = false;
    for (int i = 1; i < kSessions; ++i) {
        const Session& s = g_s[i];
        if (!s.chart || !(peer >= 0 && s.peer == peer ? key < 0 || s.key < 0 || s.key == key : s.peer < 0 && key >= 0 && s.key == key)) continue;
        scxml::api().post(s.chart, n);
        taken = true;
    }
    if (!taken && g_s[0].chart) scxml::api().post(g_s[0].chart, n);
}

// 結果類的名稱不能送給別人，別人送來的也不收。同一條通道一秒最多記一次。way：0–7 是往來對象，8 是經過 z-init 的
bool refuse(uint32_t way, bool in, const char* ev) {
    if (!svc::reserved(ev)) return false;
    static uint64_t last[2][svc::kMaxPeers + 1];
    uint64_t& t = last[in][way];
    const uint64_t now = sys::now();
    if (t && now - t < g_boot.clock_hz) return true;
    t = now;
    char line[128];
    size_t n = 0;
    auto add = [&](const char* s) { while (*s && n < sizeof line - 1) line[n++] = *s++; };
    add("dropped reserved event ");
    add(ev);
    add(in ? " from " : " to ");
    add(way < svc::kMaxPeers ? g_boot.peer[way].name : "another service");
    line[n] = 0;
    zt::log(line);
    return true;
}

bool tell_init(RingOp op, const Body& body, const char* name, uint8_t child = 0) {
    if (!svc::push(g_out, op, body, name, child)) return false;
    sys::Msg m;
    sys::ipc(abi::Op::Send, svc::kSlotInitNote, m);
    return true;
}
bool tell_init(RingOp op, uint64_t number, const char* name) { return tell_init(op, svc::number(number), name); }

bool tell_peer(const char* name, const char* ev, const Body& body) {
    for (uint32_t k = 0; k < peers(); ++k) {
        if (!g_boot.peer[k].out || !eq(g_boot.peer[k].name, name)) continue;
        if (refuse(k, false, ev) || !svc::push(to_peer(k), RingOp::Event, body, ev)) return false; // 滿了：不等
        sys::Msg m;
        sys::ipc(abi::Op::Send, svc::kSlotPeerNote + k, m);
        return true;
    }
    return false; // 清單上沒有這條
}

// ---- 請求和回覆 ----
struct Served { uint32_t size; void (*fn)(int, const void*, void (*)()); void (*user)(); } g_served[16]; // 照 rpc 的編號
void (*g_client_gone)(int) = nullptr;
bool g_waiting[svc::kMaxClients];                  // 還沒回覆
uint32_t g_clients_seen[svc::kMaxClients];
uint32_t clients() { return g_boot.client_count <= svc::kMaxClients ? g_boot.client_count : 0; }
uint8_t* window(uint64_t va, uint32_t k) { return reinterpret_cast<uint8_t*>(va + uint64_t(k) * svc::kCallPages * 4096); }
void look_at_clients() {
    for (uint32_t k = 0; k < clients(); ++k) {
        const uint32_t now = g_debug.clients[k], before = g_clients_seen[k];
        if (now == before) continue;
        g_clients_seen[k] = now;
        if (!before) continue;
        if (now >> 1 == before >> 1 && now & 1) continue;
        g_waiting[k] = false; // 等著的那一個跟著它不見了，核心已經把回覆的權能收走
        if (g_client_gone) g_client_gone(int(k));
    }
}
void take_call(uint32_t badge, const sys::Msg& m) {
    const uint32_t client = badge - 1, number = uint32_t(m.tag >> 32), size = m.mr[0] <= 4096 ? uint32_t(m.mr[0]) : 0;
    look_at_clients(); // 它可能剛重啟：先放掉上一代的
    sys::Msg r;
    r.tag = uint64_t(1) << 32;
    if (client >= clients() || number >= 16 || !g_served[number].fn || g_waiting[client]) { sys::ipc(abi::Op::Reply, 0, r); return; }
    r.mr[0] = svc::kSlotReply + client;
    if (sys::ipc(abi::Op::SaveReply, 0, r) != abi::Status::Ok) return;
    g_waiting[client] = true;
    alignas(8) static uint8_t copy[4096]; // 先抄出來：對方還能改那一頁
    const Served& s = g_served[number];
    for (uint32_t i = 0; i < s.size; ++i) copy[i] = i < size ? static_cast<const volatile uint8_t*>(window(svc::kServeVa, client))[i] : 0;
    s.fn(int(client), copy, s.user);
}

// ---- 停點：在這個函式裡故障，z-init 就知道是停點，不是當掉 ----
[[gnu::noinline]] void stop_here(Stop kind) {
    g_status.stopped = kind;
#if defined(__x86_64__)
    asm volatile("int3" ::: "memory");
#elif defined(__aarch64__)
    asm volatile("brk #0" ::: "memory");
#else
    asm volatile("ebreak" ::: "memory");
#endif
    g_status.stopped = Stop::None;
}
void maybe_stop(Stop kind, const char* name) {
    if (!g_debug.enabled) [[likely]] return;
    for (const volatile svc::StopAt& s : g_debug.stop) {
        if (s.kind != kind) continue;
        size_t i = 0;
        if (s.name[0] && kind != Stop::Exec) {
            for (; name && i < sizeof s.name - 1 && name[i] && name[i] == s.name[i]; ++i) {}
            if (!name || name[i] != s.name[i]) continue;
        }
        return stop_here(kind); // 符合好幾個也只停一次
    }
}

void show_state() {
    const auto& a = scxml::api();
    const scxml::Mask conf = a.configuration(g_s[0].chart);
    g_status.configuration = conf;
    size_t n = 0;
    for (int i = 0; i < a.state_count(g_s[0].chart); ++i) {
        const char* id = a.state_id(g_s[0].chart, i);
        if (!(conf >> i & 1) || !a.is_atomic(g_s[0].chart, i) || !id) continue;
        if (n && n < 62) g_status.state[n++] = ',';
        for (; *id && n < 63; ++id) g_status.state[n++] = *id;
    }
    g_status.state[n] = 0;
}
void show_names() { // 主圖有哪些 state：看板、z-chart 用（後來加的服務、換過的圖，建置時的表裡沒有）
    const auto& a = scxml::api();
    const auto* c = g_s[0].chart;
    size_t n = 0;
    constexpr size_t kEnd = sizeof g_status.names - 1;
    for (int i = 0; i < a.state_count(c); ++i) {
        const char* id = a.state_id(c, i);
        size_t len = 0;
        while (id && id[len]) ++len;
        if (!len || n + len + 2 > kEnd) continue;
        char depth = '0';
        for (int p = a.parent(c, i), k = 0; p >= 0 && k < 9; p = a.parent(c, p), ++k) if (a.state_id(c, p) && *a.state_id(c, p)) ++depth;
        g_status.names[n++] = depth;
        for (size_t k = 0; k <= len; ++k) g_status.names[n++] = id[k];
    }
    g_status.names[n] = 0;
}
void show_copy(int s) { // 每一份圖現在在哪個 state（zeton/service_abi.h 的 Status::copy）
    if (s >= int(svc::Status::kMaxCopies)) return;
    auto& c = g_status.copy[s];
    const auto& a = scxml::api();
    if (!g_s[s].chart) { c.state[0] = 0; return; }
    const scxml::Mask conf = a.configuration(g_s[s].chart);
    const char* id = "";
    for (int i = 0; i < a.state_count(g_s[s].chart); ++i) if (conf >> i & 1 && a.is_atomic(g_s[s].chart, i) && a.state_id(g_s[s].chart, i)) id = a.state_id(g_s[s].chart, i);
    put(c.state, id);
}

// ---- 直譯器的 hooks。ctx = 第幾個 session ----
int which(void* ctx) { return int(reinterpret_cast<intptr_t>(ctx)); }

void on_trace(void* ctx, int, Trace t, uint16_t a, uint16_t b, const char* text) {
    const int s = which(ctx);
    const char* id = t == Trace::Event || t == Trace::Error ? nullptr : scxml::api().state_id(g_s[s].chart, a);
    if (t == Trace::Event) g_now = text >= g_names[0] && text < g_names[0] + sizeof g_names ? g_origin[(text - g_names[0]) / 64] : Origin{};
    if (t == Trace::Event && g_now.peer >= 0) b = uint16_t(g_boot.peer[g_now.peer].id);
    if (t <= Trace::Exec) fly(uint8_t(t), s, a, b, t == Trace::Enter ? id : text, t == Trace::Event ? g_now.body : Body{}); // 進入的 state 也記名稱：給人看的
    switch (t) {
    case Trace::Event:
        put(g_status.event, text);
        ++g_status.events;
        maybe_stop(Stop::Event, text);
        break;
    case Trace::Transition: ++g_status.transitions; maybe_stop(Stop::Transition, id); break;
    case Trace::Enter:
    case Trace::Exit:
        if (!s) show_state();
        show_copy(s);
        if (t == Trace::Exit && id && g_s[s].timeout_state && eq(id, g_s[s].timeout_state)) g_s[s].timeout_at = 0;
        maybe_stop(t == Trace::Enter ? Stop::Enter : Stop::Exit, id);
        break;
    case Trace::Exec: maybe_stop(Stop::Exec, nullptr); break;
    case Trace::Error: put(g_status.note, text); break;
    default: break;
    }
}
void call_bindings(int s, zt::On on, const char* state, const char* ev) {
    if (!g_s[s].self) return;
    zt::each_action(scxml::api().name(g_s[s].chart), on, state, ev, [&](const zt::Binding& b) {
        const int was = g_acting;
        const char* before = g_entering;
        g_acting = s;
        g_entering = on == zt::On::Exit ? nullptr : state;
        b.fn(g_s[s].self);
        g_acting = was;
        g_entering = before;
    });
}
void on_enter(void* c, int, const char* st) { call_bindings(which(c), zt::On::Enter, st, nullptr); }
void on_exit(void* c, int, const char* st) { call_bindings(which(c), zt::On::Exit, st, nullptr); }
void on_transition(void* c, int, const char* st, const char* ev) { call_bindings(which(c), zt::On::Event, st, ev); }

void on_send(void* ctx, int, const char* ev, const char* target) {
    const int s = which(ctx);
    const Body body = zt::fill(scxml::api().name(g_s[s].chart), g_s[s].self, ev); // 送的是這一份圖自己的
    bool ok = false;
    if (eq(target, "#_parent")) {
        if (s) { post_to(g_s[s].parent, "", ev, body); ok = true; }
        else ok = zt::send_parent(ev, body);
    } else if (const zt::Sent r = g_route ? g_route(s, target, ev, body) : zt::Sent::NotMine; r != zt::Sent::NotMine) {
        ok = r == zt::Sent::Ok;
    } else if (eq(target, "#_peer")) ok = g_s[s].peer >= 0 && tell_peer(g_boot.peer[g_s[s].peer].name, ev, body);
    else if (eq(target, "#_terminal")) ok = zt::terminal().page && tell_peer(zt::terminal().peer, ev, body);
    else if (target[0] == '#' && target[1] == '_') {
        for (int i = 1; i < kSessions && !ok; ++i)
            if (g_s[i].chart && g_s[i].parent == s && *g_s[i].id && eq(g_s[i].id, target + 2)) { post_to(i, "", ev, body); ok = true; }
        for (int i = 0; i < 8 && !ok; ++i)
            if (g_remote[i].used && g_remote[i].owner == s && eq(g_remote[i].id, target + 2)) { ok = !refuse(svc::kMaxPeers, false, ev) && tell_init(RingOp::ToChild, body, ev, uint8_t(i)); break; }
    }
    else if (eq(target, "#z-init")) ok = tell_init(RingOp::ToInit, body, ev); // z-init 自己看是哪張圖的、這支服務可不可以送
    else if (target[0] == '#') ok = tell_peer(target + 1, ev, body); // #z-…：services.xml 有寫 <send to> 才有通道
    if (!ok) raise_to(s, "", "error.communication");
}
void on_log(void*, int, const char* label, const char* expr) {
    char line[128];
    size_t n = 0;
    auto add = [&](const char* s) { for (; s && *s && n < sizeof line - 1; ++s) line[n++] = *s; };
    add(label);
    if (label && expr) add(" ");
    add(expr);
    line[n] = 0;
    zt::log(line);
}

void close(int s) { // 子圖收掉，連同它自己叫起來的。還沒走到 <final> 的要先做完 <onexit>（W3C）
    scxml::api().cancel(g_s[s].chart);
    for (int i = 1; i < kSessions; ++i)
        if (g_s[i].chart && g_s[i].parent == s) close(i);
    for (int i = 0; i < 8; ++i)
        if (g_remote[i].used && g_remote[i].owner == s) { g_remote[i].used = false; tell_init(RingOp::Cancel, uint64_t(i), nullptr); }
    g_s[s].chart = nullptr;
    show_copy(s);
}

bool open(int s, const char* text, size_t len, const char** error); // 前面的 hooks 要用到
void drain();

// 用 <invoke> 叫起的子圖：物件是 ZT_OBJECT 登記的那一個。圖有動作卻沒有物件就不收，免得悄悄不執行
bool find_self(int s, const char** why) {
    const char* name = scxml::api().name(g_s[s].chart);
    g_s[s].self = nullptr;
    for (const auto* o = __start_zt_objects; o != __stop_zt_objects; ++o) if (names::same_module(o->module, name)) g_s[s].self = o->self;
    if (g_s[s].self) return true;
    for (const auto *b = zt::bindings_begin(), *end = zt::bindings_end(); b != end; ++b)
        if (names::same_module(b->module, name)) { *why = "this sub-chart has actions but no ZT_OBJECT"; return false; }
    return true;
}

void on_invoke(void* ctx, int, const char* id, const char* type, const char* src) {
    const int s = which(ctx);
    if (eq(type, "scxml") || eq(type, "http://www.w3.org/TR/scxml/")) {
        for (const auto* c = __start_zt_charts + 1; c < __stop_zt_charts; ++c) {
            if (!eq(c->name, src)) continue;
            for (int i = 1; i < kSessions; ++i) {
                if (g_s[i].chart) continue;
                const char* why = nullptr;
                g_s[i].id = id;
                g_s[i].parent = int8_t(s);
                g_s[i].key = -1;
                g_s[i].peer = -1;
                if (!open(i, c->begin, size_t(c->end - c->begin), &why) || !find_self(i, &why)) { put(g_status.note, why); g_s[i].chart = nullptr; show_copy(i); break; }
                scxml::api().start(g_s[i].chart);
                return;
            }
        }
    } else if (eq(type, "zeton:service")) {
        for (int i = 0; i < 8; ++i) {
            if (g_remote[i].used) continue;
            g_remote[i] = {id, int8_t(s), true};
            if (tell_init(RingOp::Invoke, uint64_t(i), src)) return;
            g_remote[i].used = false;
            break;
        }
    }
    raise_to(s, "error.invoke.", id);
}
void on_cancel(void* ctx, int, const char* id) {
    const int s = which(ctx);
    for (int i = 1; i < kSessions; ++i)
        if (g_s[i].chart && g_s[i].parent == s && eq(g_s[i].id, id)) close(i);
    for (int i = 0; i < 8; ++i)
        if (g_remote[i].used && g_remote[i].owner == s && eq(g_remote[i].id, id)) { g_remote[i].used = false; tell_init(RingOp::Cancel, uint64_t(i), nullptr); }
}

bool open(int s, const char* text, size_t len, const char** error) {
    g_s[s].timeout_at = 0;
    g_s[s].timeout_state = nullptr;
    g_s[s].arena = s ? Arena{g_heap + kMainHeap + size_t(s - 1) * kSubHeap, kSubHeap, 0} : Arena{g_heap, kMainHeap, 0};
    scxml::Hooks h;
    h.ctx = reinterpret_cast<void*>(intptr_t(s));
    h.trace = on_trace;
    h.on_enter = on_enter;
    h.on_exit = on_exit;
    h.on_transition = on_transition;
    h.on_invoke = on_invoke;
    h.on_cancel = on_cancel;
    h.send = on_send;
    h.log = on_log;
    *error = "out of memory";
    g_s[s].chart = scxml::api().create(&g_s[s].arena);
    if (!g_s[s].chart || !scxml::api().load(g_s[s].chart, text, len, &g_s[s].arena, s, &h, error)) return false;
    if (!s) show_names(); // 在檢查碼之前：看的人看到檢查碼變了才重讀
    if (s < int(svc::Status::kMaxCopies)) {
        g_status.copy[s].sum = flow::sum(text, len);
        put(g_status.copy[s].chart, scxml::api().name(g_s[s].chart));
    }
    if (g_status.copies < uint32_t(s) + 1) g_status.copies = uint32_t(s) + 1;
    return true;
}

// 程式綁了、圖上卻沒有的 state：那個動作永遠不會執行，所以這張圖不能用
const char* missing_state(int s) {
    const auto& a = scxml::api();
    for (const auto *b = zt::bindings_begin(), *end = zt::bindings_end(); b != end; ++b) {
        if (!names::same_module(b->module, a.name(g_s[s].chart))) continue;
        bool found = false;
        for (int i = 0; i < a.state_count(g_s[s].chart) && !found; ++i) found = a.state_id(g_s[s].chart, i) && eq(a.state_id(g_s[s].chart, i), b->state);
        if (!found) return b->state;
    }
    return nullptr;
}

bool named(const char* chart, const char* file) { // 圖的名稱要和內建的那張一樣（檔名去掉 .scxml）；不一定和服務同名
    while (*chart && *chart == *file) ++chart, ++file;
    return !*chart && eq(file, ".scxml");
}
void load_main() {
    const auto& builtin = __start_zt_charts[0];
    const char* why = nullptr;
    if (g_boot.chart_size) {
        const bool ok = open(0, reinterpret_cast<const char*>(svc::kChartVa), g_boot.chart_size, &why);
        if (ok && !named(scxml::api().name(g_s[0].chart), builtin.name)) why = "the chart has another name";
        else if (ok) {
            const char* st = missing_state(0);
            if (!st) { g_status.chart_from = 1; return; }
            put(g_status.note, "missing state: ");
            size_t n = 15;
            for (; *st && n < 95; ++st) g_status.note[n++] = *st;
            g_status.note[n] = 0;
            why = nullptr;
        }
        if (why) put(g_status.note, why);
    }
    if (!open(0, builtin.begin, size_t(builtin.end - builtin.begin), &why)) {
        zt::log(why);
        *reinterpret_cast<volatile int*>(8) = 0; // 內建的圖都讀不懂：當成故障，讓 z-init 處理
    }
}

void run_charts() { // 一張圖會送事件給另一張，所以跑到都沒事為止
    const auto& a = scxml::api();
    for (bool again = true; again;) {
        again = false;
        for (int s = 0; s < kSessions; ++s) {
            if (!g_s[s].chart) continue;
            const uint32_t before = g_status.events;
            if (a.running(g_s[s].chart)) a.process(g_s[s].chart);
            again |= g_status.events != before;
            if (s && g_s[s].chart && !a.running(g_s[s].chart)) { // 子圖走到頂層 <final>
                const int parent = g_s[s].parent;
                const char* id = g_s[s].id;
                close(s);
                if (*id) post_to(parent, "done.invoke.", id);
                again = true;
            }
        }
    }
    if (!g_status.finished && !a.running(g_s[0].chart)) {
        g_status.finished = 1;
        for (int i = 1; i < kSessions; ++i) if (g_s[i].chart && g_s[i].parent == 0) close(i);
        tell_init(RingOp::Done, Body{}, nullptr);
    }
    if (g_status.event[0]) put(g_status.last, g_status.event);
    g_status.event[0] = 0;
    g_now = {};
}

// 往來對象有沒有變：中間錯過幾次都沒關係，只看上次和現在
void look_at_peers() {
    for (uint32_t k = 0; k < peers(); ++k) {
        const uint32_t now = g_debug.peers[k], before = g_seen[k];
        if (now == before) continue;
        g_seen[k] = now;
        if (before & 1) { post_from(int8_t(k), {}, "peer.down.", g_boot.peer[k].name); run_charts(); }
        if (now & 1) { post_from(int8_t(k), {}, "peer.up.", g_boot.peer[k].name); run_charts(); }
    }
}

// 每個往來對象一次收一個，輪流：誰都占不滿我們
void drain_peers() {
    svc::EventRing::Entry e;
    for (bool again = true; again;) {
        again = false;
        for (uint32_t k = 0; k < peers(); ++k) {
            if (!g_boot.peer[k].in) continue;
            const svc::Pop r = svc::pop(from_peer(k), e);
            if (r == svc::Pop::Empty) continue;
            if (r == svc::Pop::Broken) { // 對方亂寫。丟掉就好，不必陪它一起重啟
                svc::skip_all(from_peer(k));
                put(g_status.note, "corrupted event channel");
                tell_init(RingOp::Broken, uint64_t(g_boot.peer[k].id), nullptr);
                continue;
            }
            again = true;
            if (e.op != RingOp::Event || refuse(k, true, e.name)) continue;
            post_from(int8_t(k), svc::body_of(e), "", e.name);
            run_charts();
        }
        if (again) { look_at_peers(); drain(); } // 一直有人送時，z-init 的事也不能等
    }
}

void drain() {
    svc::EventRing::Entry e;
    for (int n = 0; n < 64; ++n) {
        switch (svc::pop(g_in, e)) {
        case svc::Pop::Empty: return;
        case svc::Pop::Broken: return; // z-init 寫壞的？它重啟我們時會整頁清掉
        case svc::Pop::Ok: break;
        }
        const uint64_t n8 = svc::number_of(e);
        if (e.op == RingOp::Event) { const Body b = svc::body_of(e);
            if (e.child && e.child <= 8 && g_remote[e.child - 1].used) post_to(g_remote[e.child - 1].owner, "", e.name, b); // 用 <invoke> 叫起的那支送給 #_parent：給叫它的那一份圖
            else if (!g_take || !g_take(e.name, b)) post_from(-1, b, "", e.name);
        }
        else if ((e.op == RingOp::InvokeDone || e.op == RingOp::InvokeError) && n8 < 8 && g_remote[n8].used) {
            g_remote[n8].used = false;
            post_to(g_remote[n8].owner, e.op == RingOp::InvokeDone ? "done.invoke." : "error.invoke.", g_remote[n8].id);
        }
        run_charts(); // 一次一個：直譯器的佇列比通道短
    }
}
} // namespace

namespace zt {
void post(const char* ev) { g_acting >= 0 ? raise_to(g_acting, "", ev) : ::post_to(0, "", ev); }
void post_to(int s, const char* ev) { if (s >= 0 && s < kSessions) ::post_to(s, "", ev); }
int acting() { return g_acting; }
uint32_t id() { return g_boot.id; }
uint64_t clock_hz() { return g_boot.clock_hz; }
uint32_t generation() { return g_boot.generation; }
bool in(int s, const char* state) { return s >= 0 && s < kSessions && g_s[s].chart && scxml::api().is(g_s[s].chart, state); }
bool to_init(const char* ev, const Body& body) { return tell_init(RingOp::ToInit, body, ev); }
void on_message(bool (*fn)(const char*, const Body&)) { g_take = fn; }
void on_send(Sent (*fn)(int, const char*, const char*, const Body&)) { g_route = fn; }
int open(const char* file, void* self, int64_t key, const char* peer) {
    for (const auto* c = __start_zt_charts; c < __stop_zt_charts; ++c) {
        if (!eq(c->name, file)) continue;
        for (int i = 1; i < kSessions; ++i) {
            if (g_s[i].chart) continue;
            const char* why = nullptr;
            g_s[i].id = "";
            g_s[i].parent = 0;
            g_s[i].self = self;
            g_s[i].key = key;
            g_s[i].peer = -1;
            for (uint32_t k = 0; peer && k < peers(); ++k) if (eq(g_boot.peer[k].name, peer)) g_s[i].peer = int8_t(k);
            if (!::open(i, c->begin, size_t(c->end - c->begin), &why)) { log(why); g_s[i].chart = nullptr; show_copy(i); return -1; }
            scxml::api().start(g_s[i].chart);
            return i;
        }
    }
    return -1;
}
void close(int s) { if (s > 0 && s < kSessions && g_s[s].chart) ::close(s); }
bool send_parent(const char* ev, const Body& body) { return g_boot.invoked && !refuse(svc::kMaxPeers, false, ev) && tell_init(RingOp::ToParent, body, ev); }
void log(const char* text) {
    char line[160] = "[";
    size_t n = 1;
    auto add = [&](const char* s) { for (; *s && n < sizeof line - 2; ++s) line[n++] = *s; };
    add(g_boot.name);
    add("] ");
    add(text ? text : "");
    line[n++] = '\n';
    line[n] = 0;
    sys::print(line, true);
}
void timeout(uint32_t ms) {
    if (g_acting < 0) return;
    g_s[g_acting].timeout_state = g_entering;
    g_s[g_acting].timeout_at = g_entering ? sys::now() + g_boot.clock_hz / 1000 * ms : 0;
}
static svc::Term* term_page(uint32_t k) { return reinterpret_cast<svc::Term*>(svc::kTermVa + k * 0x1000); }
bool has_pane() { return g_boot.pane; }
Terminal terminal() {
    for (uint32_t k = 0; k < peers(); ++k) if (g_boot.peer[k].term == 1) return {g_boot.peer[k].name, term_page(k)};
    return {"", nullptr};
}
Terminal terminal(int n) {
    for (uint32_t k = 0; k < peers(); ++k) if (g_boot.peer[k].term == 2 && !n--) return {g_boot.peer[k].name, term_page(k)};
    return {"", nullptr};
}
void wake(const char* peer) {
    for (uint32_t k = 0; k < peers(); ++k) {
        if (!g_boot.peer[k].out || !eq(g_boot.peer[k].name, peer)) continue;
        sys::Msg m;
        sys::ipc(abi::Op::Send, svc::kSlotPeerNote + k, m);
    }
}
Managed manage(svc::ManageOp op, const char* arg, uint64_t number, bool check_only) {
    auto& page = *reinterpret_cast<svc::Manage*>(svc::kManageVa);
    if (!g_boot.manage) return {svc::ManageResult::Denied, 0, "", 0};
    for (;;) { // z-init 換人接手時會被打斷：重送。重複做也沒關係的才會改東西兩次（工作在 z-init 那邊擋）
        put(page.arg, arg);
        svc::fence();
        sys::Msg m;
        m.tag = uint64_t(svc::kCallManage) << 32 | 2;
        m.mr[0] = uint64_t(op) | (check_only ? svc::kManageCheck : 0);
        m.mr[1] = number;
        const auto s = sys::ipc(abi::Op::Call, svc::kSlotInit, m);
        if (s == abi::Status::Aborted) continue;
        if (s != abi::Status::Ok || m.tag >> 32) return {svc::ManageResult::Denied, 0, "", 0};
        return {svc::ManageResult(m.mr[0]), m.mr[2], page.text, uint32_t(m.mr[1] < sizeof page.text ? m.mr[1] : sizeof page.text)};
    }
}
bool up(const char* service) {
    for (uint32_t k = 0; k < peers(); ++k) if (eq(g_boot.peer[k].name, service)) return g_debug.peers[k] & 1;
    return false;
}
void progress(uint64_t n) { g_status.progress = n; }
void poll(void (*fn)(), uint32_t ms) {
    g_poll = fn;
    g_poll_every = g_boot.clock_hz / 1000 * ms;
    if (g_poll_at > sys::now() + g_poll_every) g_poll_at = sys::now() + g_poll_every; // 改快：不等原來那一次
}
static int callee(const char* service) {
    for (uint32_t k = 0; k < g_boot.call_count && k < svc::kMaxCalls; ++k) if (eq(g_boot.call[k].name, service)) return int(k);
    return -1;
}
bool calls(const char* service) { const int k = callee(service); return k >= 0 && g_debug.calls[k] & 1; }
uint8_t* call_data(const char* service) { const int k = callee(service); return k < 0 ? nullptr : window(svc::kCallVa, uint32_t(k)) + 4096; }
Called call(const char* service, uint32_t number, const void* request, uint32_t size, void* reply, uint32_t room) {
    const int k = callee(service);
    if (k < 0) return Called::Refused;
    if (!(g_debug.calls[k] & 1)) return Called::Absent;
    auto* page = static_cast<volatile uint8_t*>(window(svc::kCallVa, uint32_t(k)));
    for (uint32_t i = 0; i < size; ++i) page[i] = static_cast<const uint8_t*>(request)[i];
    svc::fence();
    sys::Msg m;
    m.tag = uint64_t(number) << 32 | 1;
    m.mr[0] = size;
    const auto s = sys::ipc(abi::Op::Call, svc::kSlotCall + uint32_t(k), m);
    if (s != abi::Status::Ok) return Called::Aborted;
    if (m.tag >> 32) return Called::Refused;
    for (uint32_t i = 0; i < room && i < m.mr[0]; ++i) static_cast<uint8_t*>(reply)[i] = page[i];
    return Called::Ok;
}
void serve(uint32_t number, uint32_t size, void (*fn)(int, const void*, void (*)()), void (*user)()) { if (number < 16) g_served[number] = {size, fn, user}; }
uint8_t* client_data(int client) { return window(svc::kServeVa, uint32_t(client)) + 4096; }
void answer(int client, const void* reply, uint32_t size) {
    if (client < 0 || uint32_t(client) >= clients() || !g_waiting[client]) return;
    g_waiting[client] = false;
    auto* page = static_cast<volatile uint8_t*>(window(svc::kServeVa, uint32_t(client)));
    for (uint32_t i = 0; i < size; ++i) page[i] = static_cast<const uint8_t*>(reply)[i];
    svc::fence();
    sys::Msg m;
    m.tag = 1;
    m.mr[0] = size;
    sys::ipc(abi::Op::Reply, svc::kSlotReply + uint32_t(client), m); // 它已經死了：那一格早就空了
}
void on_client_gone(void (*fn)(int)) { g_client_gone = fn; }

const char* event() { return g_status.event; }
const char* from() { return g_now.peer >= 0 ? g_boot.peer[g_now.peer].name : ""; }
const Body& body() { return g_now.body; }
bool send(const char* service, const char* ev, const Body& body) { return tell_peer(service, ev, body); }

int run(void* self) {
    g_s[0].self = self;
    g_s[0].key = g_s[0].peer = -1;
    for (;;) { // z-init 換人接手時，這個呼叫會被打斷：重送就好，做兩次也沒關係
        sys::Msg m;
        m.tag = uint64_t(svc::kCallReady) << 32 | 3;
        m.mr[0] = svc::kAbiVersion;
        m.mr[1] = svc::kRingVersion;
        m.mr[2] = scxml::api().magic == scxml::kApiMagic ? scxml::api().version : 0;
        const auto s = sys::ipc(abi::Op::Call, svc::kSlotInit, m);
        if (s == abi::Status::Aborted) continue;
        if (s == abi::Status::Ok && m.tag >> 32 == 0) break;
        for (;;) sys::call(svc::kSlotThread, abi::Method::Suspend); // 不讓我們跑
    }
    load_main();
    g_flight.head = g_flight.head / 8 * 8; // 上次可能寫到一半，或被寫壞
    fly(svc::kFlightStart, 0, uint16_t(g_status.chart_from), 0, nullptr);
    g_status.magic = svc::kStatusMagic;
    scxml::api().start(g_s[0].chart);
    run_charts();
    sys::call(svc::kSlotThread, abi::Method::BindNotification, svc::kSlotNote);
    uint64_t armed = 0;
    for (;;) {
        ++g_status.beats;
        look_at_peers();
        look_at_clients();
        drain();
        drain_peers();
        run_charts();
        for (int i = 0; i < kSessions; ++i) {
            if (!g_s[i].chart || !g_s[i].timeout_at || sys::now() < g_s[i].timeout_at) continue;
            g_s[i].timeout_at = 0;
            ::post_to(i, "", "timeout");
            run_charts();
        }
        if (g_poll) { g_poll(); run_charts(); }
        const uint64_t t = sys::now();
        if (g_poll && t >= g_poll_at) g_poll_at = t + g_poll_every;
        uint64_t next = g_poll ? g_poll_at : 0;
        for (const Session& s : g_s) if (s.chart && s.timeout_at && (!next || s.timeout_at < next)) next = s.timeout_at;
        if (next && next != armed) sys::call(svc::kSlotThread, abi::Method::SetTimer, next, svc::kBitTimer);
        armed = next;
        sys::Msg m;
        uint32_t badge = 0;
        sys::ipc(abi::Op::Recv, clients() ? svc::kSlotServe : svc::kSlotNote, m, &badge); // 有人會叫：在端點上等，自己的訊號也會來
        if (clients() && uint32_t(m.tag >> 32) != abi::kLabelSignal) { if (badge) take_call(badge, m); }
        else if (m.mr[0] & svc::kBitTimer) armed = 0; // 響過就沒了
    }
}
} // namespace zt

extern "C" [[noreturn]] void zeton_main(uint64_t) {
    main();
    for (;;) sys::call(svc::kSlotThread, abi::Method::Suspend);
}
