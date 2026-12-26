// 同步 IPC（core/ipc.cpp、syscall.cpp）的主機端測試
//   ipc_test [步數] [種子]
// 1. 同一串隨機操作跑兩遍，一遍開快速路徑、一遍關掉：每一步之後的整個狀態（每條執行緒的暫存器、狀態、
//    佇列順序、時間片、鬧鐘）都要一樣。
// 2. 不變量：佇列和狀態對得上、欠回覆的關係兩邊一致、死掉的端點上沒有人。
// 3. 訊息：收到的一定是某人送出、還沒被收過的那一則，七個字都對。
// 4. 訊號（人送的、計時器、中斷線）：發出去的不會多也不會少；計時器不提早，到期一定有鬧鐘。
// 6. 執行緒每次改狀態，都和 kernel/thread.scxml 的直譯結果一樣；圖上每一條轉移也都真的走過。
// 7. 每次進出核心，都和 kernel/trap.scxml 的直譯結果一樣；圖上每一條轉移也都真的走過。
// 5. 故障：訊息內容正確；處理者說重來時，故障的人每個暫存器都和當時一樣。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <set>
#include <unordered_map>
#include <vector>
#include <zeton/aspace.h>
#include <zeton/ipc.h>
#include <zeton/irq.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>
#include <zeton/scxml/chart.h>
#include <zeton/statemap_lookup.h>
#include <zeton/trap.h>

using namespace zeton;
using cap::CapSlot;
using cap::Status;
using abi::Op, abi::Type;

constexpr uint64_t kPhys = 0x40000000, kRam = 4 << 20;
alignas(1 << 21) static uint8_t g_ram[kRam];
namespace zeton { KernelRoot g_root; }
namespace zeton::mm {
void* p2v(uint64_t pa) { return g_ram + (pa - kPhys); }
uint64_t v2p(const void* va) { return kPhys + uint64_t(static_cast<const uint8_t*>(va) - g_ram); }
}
struct Halted {}; // 核心停機
namespace zeton::klog { void flush() {} void puts(const char*) {} void putc(char) {} void hex(uint64_t) {} void dec(uint64_t) {} void line(const char*, const char*) {} void die() { throw Halted{}; } }
namespace zeton::charts { void print_active(const char*) {} }
namespace zeton::init { void lost() { g_root.init_lost = 0; } }
namespace zeton::klog { void finish() {} }
namespace zeton::statemap { void describe(uint64_t) {} }
static uint64_t g_now, g_alarm, g_active_root;
extern "C" void zeton_guard_fail() {}
namespace zeton::arch {
uint64_t now() { return g_now; }
void set_alarm(uint64_t d) { g_alarm = d; }
void tlb_sync_new() {}
void sync_icache(const void*, uint64_t) {}
void set_trap_frame(Context*) {}
void step_mode(bool) {}
void activate_aspace(uint64_t root, uint32_t) { g_active_root = root; }
void tlb_flush_page(uint32_t, uint64_t, bool) {}
void tlb_flush_aspace(uint32_t, bool) {}
uint32_t port_in(uint16_t, unsigned) { return 0; }
void port_out(uint16_t, unsigned, uint32_t) {}
void early_console_putc(char) {}
int early_console_getc() { return -1; }
static bool g_line_open[64];
void irq_mask(uint32_t n) { g_line_open[n] = false; }
void irq_unmask(uint32_t n) { g_line_open[n] = true; }
bool msi_message(uint32_t n, uint64_t& a, uint32_t& d) { a = 0xFEE00000; d = n; return n >= 64 && n < 66; }
bool irq_usable(uint32_t n) { return n && n < 64; }
void ctx_print(const Context&) {}
void halt_forever() { std::abort(); }
}

static uint64_t g_step, g_seed;
#define CHECK(c) do { if (!(c)) { printf("失敗 種子 %llu 第 %llu 步（快速路徑%s）：%s（第 %d 行）\n", (unsigned long long)g_seed, (unsigned long long)g_step, g_root.no_fast_ipc ? "關" : "開", #c, __LINE__); std::abort(); } } while (0)

// ---- 執行緒的狀態圖：每條執行緒一份，核心改成什麼就送什麼事件 ----
struct ThreadChart { std::vector<uint8_t> mem = std::vector<uint8_t>(96 << 10); scxml::Arena arena; scxml::Chart* c; };
static std::string g_spec;
static std::map<void*, std::unique_ptr<ThreadChart>> g_charts;
static std::map<std::pair<int, int>, uint64_t> g_walked; // (來源 state, 第幾條) → 次數
static const char* const kStateNames[] = {"inactive", "ready", "running", "send_wait", "recv_wait", "reply_wait", "faulted"};
static void chart_for(Thread* t) { // 新的執行緒
    auto x = std::make_unique<ThreadChart>();
    x->arena = {x->mem.data(), x->mem.size(), 0};
    x->c = scxml::Chart::create(x->arena);
    scxml::Hooks h;
    h.trace = [](void*, int, scxml::Trace k, uint16_t a, uint16_t b, const char*) { if (k == scxml::Trace::Transition) ++g_walked[{a, b}]; };
    const char* err = nullptr;
    if (!x->c->load(g_spec.data(), g_spec.size(), x->arena, 0, h, &err)) { printf("失敗：thread.scxml：%s\n", err ? err : "?"); std::abort(); }
    x->c->start();
    g_charts[&t->state] = std::move(x);
}
void zeton::thread_state_changes(void* cell, ThreadState from, ThreadState to) {
    auto it = g_charts.find(cell);
    if (it == g_charts.end() || from == to) return; // idle：從頭到尾不是在跑就是在佇列裡
    it->second->c->send(kStateNames[int(to)]);
    if (!it->second->c->is(kStateNames[int(to)])) {
        printf("失敗 種子 %llu 第 %llu 步：thread.scxml 沒有 %s → %s\n", (unsigned long long)g_seed, (unsigned long long)g_step, kStateNames[int(from)], kStateNames[int(to)]);
        std::abort();
    }
}

// ---- 每次進出核心：核心走了哪一條就送什麼事件 ----
static ThreadChart g_trap;
static std::string g_trap_spec;
static std::map<std::pair<int, int>, uint64_t> g_trap_walked;
static bool g_took; // 剛剛那個事件圖上有轉移
static uint64_t g_fast; // 走快速路徑的次數
static void trap_chart() {
    std::fill(g_trap.mem.begin(), g_trap.mem.end(), 0);
    g_trap.arena = {g_trap.mem.data(), g_trap.mem.size(), 0};
    g_trap.c = scxml::Chart::create(g_trap.arena);
    scxml::Hooks h;
    h.trace = [](void*, int, scxml::Trace k, uint16_t a, uint16_t b, const char*) { if (k == scxml::Trace::Transition) { ++g_trap_walked[{a, b}]; g_took = true; } };
    const char* err = nullptr;
    if (!g_trap.c->load(g_trap_spec.data(), g_trap_spec.size(), g_trap.arena, 0, h, &err)) { printf("失敗：trap.scxml：%s\n", err ? err : "?"); std::abort(); }
    g_trap.c->start();
}
void zeton::trap_moves(const char* event) {
    g_took = false;
    g_trap.c->send(event);
    g_fast += !strcmp(event, "fast");
    if (g_took) return;
    printf("失敗 種子 %llu 第 %llu 步：trap.scxml 現在不收 %s\n", (unsigned long long)g_seed, (unsigned long long)g_step, event);
    std::abort();
}

constexpr int kThreads = 8, kEps = 3, kNotes = 3, kLines = 3;
constexpr uint64_t kThreadAt = 16, kEpAt = 32, kBadged = 40, kAsAt = 60, kFree = 70, kFrames = 100, kNoteAt = 110, kNoteBadged = 114, kControl = 3, kLineAt = 120; // 格子
static CapSlot g_top;
static CapSlot* at(uint64_t i) { return cap::slot(&g_top, i); }
static Thread* thr(int i) { return at(kThreadAt + i)->type == Type::Thread ? reinterpret_cast<Thread*>(at(kThreadAt + i)->object) : nullptr; }

static uint64_t mix(uint64_t id, int i) { return (id + uint64_t(i)) * 0x9E3779B97F4A7C15ull; }

struct Run {
    std::mt19937_64 rng;
    std::vector<uint64_t> digests;
    struct Sent { uint32_t call_badge; bool reply; };
    std::unordered_map<uint64_t, Sent> in_flight; // 編號 → 送的時候那個權能的 badge（回覆沒有 badge）
    std::unordered_map<Thread*, arch::Context> frozen; // 故障時的暫存器
    std::unordered_map<ipc::Notification*, uint64_t> raised; // 發出去、還沒被收走的訊號
    std::set<Thread*> allowed; // 故障後，處理者說可以繼續的
    bool wiped = false;
    uint64_t faults = 0, retried = 0, signals = 0, timers = 0, lines = 0, together[4] = {};
    std::unordered_map<Thread*, bool> expects; // 上一個操作成功的話，暫存器裡應該是一則訊息
    uint64_t next_id = 1, hits = 0, received = 0, caps = 0, aborted = 0, switches = 0;
    uint64_t rnd(uint64_t n) { return rng() % n; }

    void make_thread(int i) {
        CHECK(cap::retype(at(2), Type::Thread, 0, &g_top, kThreadAt + i, 1) == Status::Ok || at(kThreadAt + i)->type == Type::Thread);
        Thread* t = thr(i);
        chart_for(t);
        CHECK(thread::configure(t, at(1), at(kAsAt + i % 3), fault_ep()) == Status::Ok);
        frozen.erase(t);
        CHECK(thread::set_regs(t, 0x400000, 0x500000, 0) == Status::Ok);
        t->prio = uint8_t(1 + rnd(3));
        t->recv_slot = rnd(2) ? uint32_t(kFree + i) : 0;
        expects[t] = false;
        CHECK(thread::resume(t) == Status::Ok);
    }
    CapSlot* fault_ep() { // 三分之二有人負責；要有 W
        CapSlot* s = at(kBadged + rnd(kEps) * 4 + rnd(3));
        return rnd(3) && s->type == Type::Endpoint ? s : nullptr;
    }
    ipc::Notification* note(int i) { return at(kNoteAt + i)->type == Type::Notification ? reinterpret_cast<ipc::Notification*>(at(kNoteAt + i)->object) : nullptr; }
    void make_note(int i) {
        CHECK(cap::retype(at(2), Type::Notification, 0, &g_top, kNoteAt + i, 1) == Status::Ok);
        raised.erase(note(i));
        CHECK(cap::mint(at(kNoteBadged + i), at(kNoteAt + i), cap::kWrite, 1u << i | 0x100) == Status::Ok);
    }
    void raise(ipc::Notification* n, uint64_t bits) { raised[n] |= bits; ++signals; }
    void make_ep(int i) {
        CHECK(cap::retype(at(2), Type::Endpoint, 0, &g_top, kEpAt + i, 1) == Status::Ok);
        for (int k = 0; k < 4; ++k) cap::mint(at(kBadged + i * 4 + k), at(kEpAt + i), k == 3 ? uint8_t(cap::kRead) : k == 2 ? uint8_t(cap::kWrite) : cap::kAllRights, uint32_t(100 * i + k + 1));
    }
    bool enough_memory() { return at(2)->extra + 65536 < 1ull << at(2)->size_bits; }

    void reset() { // 全部從頭：記憶體用完時也這樣
        if (at(2)->type == Type::Untyped) while (cap::revoke(at(2)) == Status::Again) {}
        while (cap::busy()) {}
        in_flight.clear();
        expects.clear();
        frozen.clear();
        raised.clear();
        while (cap::revoke(at(kControl)) == Status::Again) {}
        CHECK(cap::retype(at(2), Type::AddressSpace, 0, &g_top, kAsAt, 3) == Status::Ok);
        CHECK(cap::retype(at(2), Type::Frame, 12, &g_top, kFrames, 4) == Status::Ok);
        cap::mint(at(kFrames + 4), at(kFrames), cap::kRead, 0); // 沒有 G：不能轉送
        for (int i = 0; i < kEps; ++i) make_ep(i);
        for (int i = 0; i < kNotes; ++i) make_note(i);
        for (int i = 0; i < kThreads; ++i) make_thread(i);
        sched::leave();
    }

    void user_op(Thread* t) { // 目前這條執行緒做一個系統呼叫
        arch::Context& c = t->ctx;
        if (auto f = frozen.find(t); f != frozen.end()) { // 故障後繼續：除了 pc，全部和當時一樣
            arch::Context was = f->second;
            was.rip = c.rip;
            CHECK(!memcmp(&was, &c, sizeof c));
            frozen.erase(f);
            CHECK(allowed.erase(t)); // 一定是有人回覆說可以
            ++retried;
        }
        const bool special = expects[t] && Status(arch::ctx_d(c) & 0xFF) == Status::Ok && arch::ctx_mr(c, 0) >> 32 >= abi::kLabelFault;
        if (special && arch::ctx_mr(c, 0) >> 32 == abi::kLabelSignal) {
            CHECK( // 內容在 check() 對
                arch::ctx_mr(c, 1) && arch::ctx_d(c) >> 32 == 0);
        } else if (special) {
            CHECK(arch::ctx_mr(c, 1) == uint64_t(abi::FaultKind::Page) && arch::ctx_mr(c, 2) < abi::kUserTop && arch::ctx_mr(c, 4) == 2 && arch::ctx_mr(c, 5) == mix(arch::ctx_mr(c, 3), 9));
        } else if (expects[t]) {
            auto st = Status(arch::ctx_d(c) & 0xFF);
            if (st == Status::Ok) {
                uint64_t id = arch::ctx_mr(c, 1);
                auto it = in_flight.find(id);
                CHECK(it != in_flight.end()); // 沒見過的，或已經有人收過
                CHECK(uint32_t(arch::ctx_d(c) >> 32) == (it->second.reply ? 0 : it->second.call_badge));
                in_flight.erase(it);
                for (int i = 2; i < 7; ++i) CHECK(arch::ctx_mr(c, i) == mix(id, i));
                if (arch::ctx_mr(c, 0) & ipc::kTagCap) { ++caps; CHECK(at(t->recv_slot)->rights & cap::kGrant); CHECK(arch::ctx_mr(c, 7) == t->recv_slot && at(t->recv_slot)->type == Type::Frame); while (cap::del(at(t->recv_slot)) == Status::Again) {} }
                else CHECK(arch::ctx_mr(c, 7) == mix(id, 7) || arch::ctx_mr(c, 7) == 0); // 0：權能沒送成
                ++received;
            } else { CHECK(st == Status::Aborted || st == Status::WouldBlock || st == Status::BadRights || st == Status::BadCap || st == Status::BadOp || st == Status::BadArg); if (st == Status::Aborted) ++aborted; }
        }
        static const Op ops[] = {Op::Call, Op::Call, Op::Call, Op::ReplyRecv, Op::ReplyRecv, Op::ReplyRecv, Op::ReplyRecv, Op::Recv, Op::Recv, Op::Send, Op::TrySend, Op::TryRecv, Op::Reply, Op::SaveReply, Op::Yield};
        if (!rnd(9)) return note_op(t);
        if (!rnd(40)) return fault(t);
        Op op = ops[rnd(std::size(ops))];
        uint64_t target = rnd(12) ? kBadged + rnd(kEps * 4) : rnd(120);
        if (op == Op::SaveReply) arch::ctx_mr(c, 1) = kFree + 10 + rnd(4);
        if (op == Op::Reply) target = rnd(2) ? 0 : kFree + 10 + rnd(4);
        const bool sends = op == Op::Call || op == Op::ReplyRecv || op == Op::Send || op == Op::TrySend || op == Op::Reply;
        if (op == Op::Call && (at(target)->type != Type::Endpoint)) target = kBadged; // 不要呼叫到核心物件的方法
        if (sends) {
            uint64_t id = next_id++;
            arch::ctx_mr(c, 0) = uint64_t(rnd(30) ? rnd(3) : 0xFFFFFFF0 + rnd(16)) << 32 | 7 | (rnd(8) ? 0 : ipc::kTagCap);
            arch::ctx_mr(c, 1) = id;
            for (int i = 2; i < 8; ++i) arch::ctx_mr(c, i) = mix(id, i);
            if (arch::ctx_mr(c, 0) & ipc::kTagCap) arch::ctx_mr(c, 7) = rnd(10) ? kFrames + rnd(6) : 1000 + rnd(300);
            in_flight[id] = {at(target)->type == Type::Endpoint ? at(target)->badge : 0, op == Op::ReplyRecv || op == Op::Reply}; // 沒送成的也留著：編號不會重複，不影響檢查
        }
        if (op == Op::ReplyRecv || op == Op::Reply) {
            Thread* client = op == Op::Reply && target ? at(target)->type == Type::Reply ? reinterpret_cast<Thread*>(at(target)->object) : nullptr : t->caller;
            if (client && client->faulting && arch::ctx_mr(c, 0) >> 32 <= abi::kFaultResumeAt) allowed.insert(client);
        }
        if (CapSlot* x = at(target); (op == Op::Send || op == Op::TrySend) && x->type == Type::Notification && arch::ctx_mr(c, 0) >> 32 < ipc::kReservedLabel)
            raise(reinterpret_cast<ipc::Notification*>(x->object), x->badge ? x->badge : arch::ctx_mr(c, 1));
        expects[t] = op == Op::Call || op == Op::ReplyRecv || op == Op::Recv || op == Op::TryRecv;
        arch::ctx_d(c) = uint64_t(op) | target << 32;
        const uint64_t before = g_fast;
        CHECK(g_trap.c->is("user"));
        arch::Context* next = ipc::enter(c);
        CHECK(next == &g_root.current->ctx && g_trap.c->is("user"));
        hits += g_fast - before;
    }

    void fault(Thread* t) {
        const uint64_t a = rnd(1 << 20);
        FaultInfo f{Fault::Write, false, "test", mix(a, 9), a};
        expects[t] = false; // 上一則已經對過了
        frozen[t] = t->ctx;
        allowed.erase(t);
        const bool cared = t->fault_ep.type == Type::Endpoint;
        trap::fault(t->ctx, f);
        CHECK(t->faulting == cared);
        ++faults;
    }
    void note_op(Thread* t) { // 訊號、綁定、計時器、中斷線：都是系統呼叫
        arch::Context& c = t->ctx;
        const int i = int(rnd(kNotes)), l = int(rnd(kLines));
        ipc::Notification* n = note(i);
        for (int k = 1; k < 8; ++k) arch::ctx_mr(c, k) = 0;
        expects[t] = false;
        auto call = [&](Op op, uint64_t target, uint64_t label, uint64_t a = 0, uint64_t b = 0) {
            arch::ctx_mr(c, 0) = label << 32;
            arch::ctx_mr(c, 1) = a;
            arch::ctx_mr(c, 2) = b;
            arch::ctx_d(c) = uint64_t(op) | target << 32;
        };
        auto method = [&](uint64_t target, abi::Method m, uint64_t a = 0, uint64_t b = 0) { call(Op::Call, target, uint64_t(m), a, b); };
        const uint64_t me = kThreadAt + rnd(kThreads);
        switch (rnd(9)) {
        case 0: case 1: { const bool badged = rnd(2); const uint64_t bits = 1ull << (32 + rnd(32)); if (n) raise(n, badged ? 1u << i | 0x100 : bits); call(rnd(2) ? Op::Send : Op::TrySend, badged ? kNoteBadged + i : kNoteAt + i, 0, bits); break; }
        case 2: case 3: call(rnd(2) ? Op::Recv : Op::TryRecv, kNoteAt + i, 0); expects[t] = true; break;
        case 4: method(me, abi::Method::BindNotification, rnd(4) ? kNoteAt + i : 0); break;
        case 5: case 6: method(me, abi::Method::SetTimer, rnd(6) ? g_now + rnd(300) : 0, 1ull << (16 + rnd(8))); break;
        case 7: if (at(kLineAt + l)->type == Type::Null) method(kControl, abi::Method::IrqGet, 5 + l, kLineAt + l); else method(kLineAt + l, abi::Method::IrqBind, kNoteAt + i, 1ull << (24 + l)); break;
        case 8: method(kLineAt + l, abi::Method::IrqAck); break;
        }
        if (Op(arch::ctx_d(c) & 0xFF) == Op::Call && at(arch::ctx_d(c) >> 32)->type == Type::Null) return; // 那一格現在沒有東西
        arch::Context* next = ipc::enter(c);
        CHECK(next == &g_root.current->ctx);
    }
    void timer_due() { // 計時器中斷：先算好誰會到期，核心不能多也不能少
        for (int i = 0; i < kThreads; ++i) {
            Thread* t = thr(i);
            if (t && t->timer_at && t->timer_at <= g_now && t->ntfn.type == Type::Notification) { raise(reinterpret_cast<ipc::Notification*>(t->ntfn.object), t->timer_bits); ++timers; }
        }
        g_alarm = ~0ull;
        trap::timer();
        trap::leaving();
        for (int i = 0; i < kThreads; ++i) CHECK(!thr(i) || !thr(i)->timer_at || thr(i)->timer_at > g_now);
    }

    void settle(ipc::Notification* n) {
        if (!n->word && raised[n]) {
            bool got = wiped;
            for (int i = 0; i < kThreads; ++i) got |= thr(i) && arch::ctx_mr(thr(i)->ctx, 0) == (uint64_t(abi::kLabelSignal) << 32 | 1) && arch::ctx_mr(thr(i)->ctx, 1) == raised[n];
            CHECK(got);
            raised[n] = 0;
        }
        CHECK(raised[n] == n->word);
    }
    void outside() { // 別的事：計時器、銷毀、暫停
        int i = int(rnd(kThreads));
        Thread* t = thr(i);
        switch (rnd(15)) {
        case 14: trap::spurious(); trap::leaving(); CHECK(g_trap.c->is("user")); break; // 進來了卻沒有事
        case 11: { int k = int(rnd(kNotes)); if (rnd(6)) break; while (cap::revoke(at(kNoteAt + k)) == Status::Again) {} while (cap::del(at(kNoteAt + k)) == Status::Again) {} break; }
        case 12: case 13: { // 裝置中斷
            uint32_t n = 5 + uint32_t(rnd(kLines));
            if (!rnd(12)) { while (cap::del(at(kLineAt + n - 5)) == Status::Again) {} CHECK(!arch::g_line_open[n] && !irq::fired(n)); break; }
            const uint32_t stray = g_root.stray_irqs, want = 1 + uint32_t(rnd(3)); // 同時來一到三條：全部收完才離開
            if (want > 1) for (int k = 0; k < kLines; ++k) if (g_root.irq_table[5 + k].type == Type::Notification) arch::irq_unmask(5 + k); // 驅動都處理完了（和 IrqAck 一樣）
            uint32_t got = 0;
            for (int k = 0; k < kLines && got < want; ++k, n = n + 1 < 5 + kLines ? n + 1 : 5) {
                if (!arch::g_line_open[n]) continue;
                CapSlot& e = g_root.irq_table[n];
                ipc::Notification* to = e.type == Type::Notification ? reinterpret_cast<ipc::Notification*>(e.object) : nullptr;
                if (to) { raise(to, e.extra); ++lines; }
                trap::irq(n);
                CHECK(g_trap.c->is("irq") && !arch::g_line_open[n]);
                if (to) settle(to); // 下一條可能送到同一個地方：先對這一條
                ++got;
            }
            if (!got) break;
            ++together[got];
            trap::irq_done();
            trap::leaving();
            CHECK(g_root.stray_irqs == stray && g_trap.c->is("user"));
            break;
        }
        case 10: { // 位址空間整個收回：用它的執行緒都不能跑了，等一下重新設定
            if (rnd(4)) break;
            CapSlot* s = at(kAsAt + i % 3);
            while (cap::revoke(s) == Status::Again) {}
            while (cap::del(s) == Status::Again) {}
            break;
        }
        case 0: case 1: case 2: g_now += 40 + rnd(100); break;
        case 3: if (t && (t->state == ThreadState::Inactive || t->state == ThreadState::Faulted)) { if (t->state == ThreadState::Faulted) thread::set_regs(t, 0x400000, 0x500000, 0), expects[t] = false, frozen.erase(t); thread::resume(t); } break;
        case 4: if (t && t->state != ThreadState::Faulted) thread::stop(t, ThreadState::Inactive); break; // 和 Suspend 一樣：故障的維持故障
        case 5: if (t && t->faulting) thread::stop(t, ThreadState::Inactive); break; // 故障後等人處理時被 Suspend
        case 6: if (t) frozen.erase(t); while (cap::del(at(kThreadAt + i)) == Status::Again) {} break;
        case 7: { // 端點：執行緒的 fault_ep 也是它的權能，要撤銷才會全部消失
            int e = int(rnd(kEps));
            if (rnd(2)) for (int k = 0; k < 4; ++k) while (cap::del(at(kBadged + e * 4 + k)) == Status::Again) {}
            while (cap::revoke(at(kEpAt + e)) == Status::Again) {}
            while (cap::del(at(kEpAt + e)) == Status::Again) {}
            break;
        }
        case 9: { CapSlot *x = at(kFree + 10 + rnd(4)), *y = at(kFree + 10 + rnd(4)); if (x->type == Type::Reply && y->type == Type::Null) CHECK(cap::move(y, x) == Status::Ok); break; }
        case 8: { CapSlot* s = at(kFree + 10 + rnd(5)); while (cap::del(s) == Status::Again) {} break; } // 丟掉 Reply 權能
        }
        if (g_now >= g_alarm) timer_due();
        sched::leave();
        if (!enough_memory()) reset();
        for (int k = 0; k < kThreads; ++k) if (!thr(k) && at(kAsAt + k % 3)->type != Type::Null && !rnd(3)) { make_thread(k); sched::leave(); }
        for (int k = 0; k < kEps; ++k) if (at(kEpAt + k)->type == Type::Null) make_ep(k);
        for (int k = 0; k < kNotes; ++k) if (!note(k)) make_note(k);
        for (int k = 0; k < 3; ++k) if (at(kAsAt + k)->type == Type::Null && !rnd(3)) cap::retype(at(2), Type::AddressSpace, 0, &g_top, kAsAt + k, 1);
        for (int k = 0; k < kThreads; ++k) {
            Thread* x = thr(k);
            if (!x || x->state != ThreadState::Inactive || x->vspace.type != Type::Null || at(kAsAt + k % 3)->type == Type::Null) continue;
            while (thread::configure(x, at(1), at(kAsAt + k % 3), fault_ep()) == Status::Again) {}
            frozen.erase(x);
            wiped = true; // 剛收到的訊號可能就在被重設的暫存器裡
            CHECK(x->vspace.type == Type::AddressSpace && thread::set_regs(x, 0x400000, 0x500000, 0) == Status::Ok);
            expects[x] = false;
            thread::resume(x);
        }
        sched::leave();
    }

    int index(const Thread* t) { if (!t) return -1; if (sched::is_idle(t)) return 99; for (int i = 0; i < kThreads; ++i) if (thr(i) == t) return i; CHECK(!"指到不存在的執行緒"); return -2; }
    void check() {
        uint64_t h = 1469598103934665603ull;
        auto add = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; h ^= h >> 29; };
        std::set<const Thread*> queued;
        for (int e = 0; e < kEps; ++e) {
            if (at(kEpAt + e)->type != Type::Endpoint) continue;
            auto* ep = reinterpret_cast<ipc::Endpoint*>(at(kEpAt + e)->object);
            Thread* prev = nullptr;
            for (Thread* t = ep->head; t; prev = t, t = t->next) {
                CHECK(t->prev == prev && t->waiting_on == ep && queued.insert(t).second);
                CHECK(t->state == (ep->receiving ? ThreadState::RecvWait : ThreadState::SendWait));
                add(uint64_t(index(t)) << 8 | uint64_t(e));
            }
            CHECK(ep->tail == prev);
        }
        for (int e = 0; e < kNotes; ++e) {
            ipc::Notification* n = note(e);
            if (!n) continue;
            Thread* prev = nullptr;
            for (Thread* t = n->head; t; prev = t, t = t->next) {
                CHECK(t->prev == prev && t->waiting_on == n && queued.insert(t).second && t->state == ThreadState::RecvWait);
                add(uint64_t(index(t)) << 24 | uint64_t(e));
            }
            CHECK(n->tail == prev && !(n->head && n->word)); // 有人在等就不會有沒收的
            if (n->bound) {
                CHECK(n->bound->ntfn.type == Type::Notification && n->bound->ntfn.object == reinterpret_cast<uint64_t>(n));
                CHECK(!n->word || n->bound->slow);
                CHECK(!n->word || n->bound->state != ThreadState::RecvWait || n->bound->waiting_on->type != uint8_t(Type::Endpoint));
            }
            // 發出去的不是還記著，就是這一步剛被某一條執行緒整個收走
            settle(n);
            add(n->word); add(uint64_t(index(n->bound)));
        }
        const Thread* last = nullptr;
        int timed = 0;
        for (Thread* t = g_root.timers; t; last = t, t = t->timer_next) { CHECK(t->timer_prev == last && t->timer_at && (!last || last->timer_at <= t->timer_at)); index(t); ++timed; }
        for (int i = 0; i < kThreads; ++i) if (thr(i)) { timed -= thr(i)->timer_at != 0; add(thr(i)->timer_at); }
        CHECK(!timed && (!g_root.timers || g_root.alarm <= g_root.timers->timer_at));
        for (int p = 0; p < 64; ++p) for (Thread* t = g_root.ready[p].head; t; t = t->next) { CHECK(t->state == ThreadState::Ready && queued.insert(t).second); add(uint64_t(index(t)) << 16 | uint64_t(p)); }
        for (int i = 0; i < kThreads; ++i) {
            Thread* t = thr(i);
            add(t ? uint64_t(ThreadState(t->state)) + 1 : 0);
            if (!t) continue;
            const bool waits = t->state == ThreadState::SendWait || t->state == ThreadState::RecvWait;
            CHECK(waits == bool(t->waiting_on) && (!waits || queued.count(t)));
            CHECK((t->state == ThreadState::ReplyWait) == (t->replier || t->reply_cap) && !(t->replier && t->reply_cap));
            if (t->replier) CHECK(t->replier->caller == t && (!t->faulting || t->replier->slow));
            if (t->faulting) CHECK((t->state == ThreadState::SendWait || t->state == ThreadState::ReplyWait) && !memcmp(&t->ctx, &frozen.at(t), sizeof t->ctx));
            add(t->faulting);
            if (t->caller) CHECK(t->caller->replier == t && t->caller->state == ThreadState::ReplyWait);
            if (t->reply_cap) CHECK(t->reply_cap->type == Type::Reply && t->reply_cap->object == reinterpret_cast<uint64_t>(t));
            CHECK((t->state == ThreadState::Running) == (g_root.current == t));
            add(t->prio); add(uint64_t(index(t->caller))); add(uint64_t(index(t->replier)));
            for (size_t k = 0; k < sizeof(t->ctx) / 8; ++k) add(reinterpret_cast<uint64_t*>(&t->ctx)[k]);
        }
        for (int i = 0; i < 4; ++i) { CapSlot* s = at(kFree + 10 + i); if (s->type == Type::Reply) CHECK(reinterpret_cast<Thread*>(s->object)->reply_cap == s); }
        Thread* c = g_root.current;
        CHECK(sched::is_idle(c) || !g_root.ready[c->prio].head || g_root.alarm <= g_root.slice_end); // 同級有人在等，時間到一定會醒
        CHECK(63 - __builtin_clzll(g_root.ready_bits | 1) <= c->prio);
        CHECK(g_active_root == (sched::is_idle(c) ? 0 : mm::v2p(reinterpret_cast<void*>(c->vspace.object))) || (sched::is_idle(c) && !g_root.active_aspace));
        add(uint64_t(index(c))); add(g_root.slice_end); add(g_alarm); add(g_now);
        digests.push_back(h);
        wiped = false;
    }

    void go(uint64_t steps, bool fast) {
        memset(g_ram, 0, kRam);
        g_root = KernelRoot{};
        g_now = 1000; g_alarm = ~0ull; g_active_root = 0;
        g_root.no_fast_ipc = !fast;
        g_root.page_root = kPhys + 0x1000;
        g_root.slice = 100;
        g_top = CapSlot{};
        cap::put_root(&g_top, Type::CNode, reinterpret_cast<uint64_t>(g_ram + 0x10000), 9);
        cap::put_root(at(1), Type::CNode, g_top.object, 9);
        cap::put_root(at(2), Type::Untyped, kPhys + (2 << 20), 21);
        cap::put_root(at(kControl), Type::IrqControl, 0, 0);
        memset(arch::g_line_open, 0, sizeof arch::g_line_open);
        rng.seed(g_seed);
        sched::init();
        trap_chart();
        reset();
        for (g_step = 1; g_step <= steps; ++g_step) {
            const Thread* before = g_root.current;
            g_now += rnd(4);
            if (g_now >= g_alarm) timer_due();
            else if (sched::is_idle(g_root.current) || !rnd(12)) outside();
            else user_op(g_root.current);
            if (g_root.current != before) ++switches;
            check();
        }
    }
};

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    uint64_t steps = argc > 1 ? strtoull(argv[1], nullptr, 0) : 300000;
    g_seed = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1;
    { std::ifstream f(argc > 3 ? argv[3] : "kernel/thread.scxml"); std::stringstream s; s << f.rdbuf(); g_spec = s.str(); }
    { std::ifstream f(argc > 4 ? argv[4] : "kernel/trap.scxml"); std::stringstream s; s << f.rdbuf(); g_trap_spec = s.str(); }
    static Run a, b;
    a.go(steps, true);
    b.go(steps, false);
    for (uint64_t i = 0; i < steps; ++i)
        if (a.digests[i] != b.digests[i]) { printf("失敗 種子 %llu：快速路徑和一般路徑在第 %llu 步結果不同\n", (unsigned long long)g_seed, (unsigned long long)i + 1); return 1; }
    printf("通過 %llu 步 × 2（種子 %llu）：快速路徑 %llu 次、收到 %llu 則、轉送權能 %llu 個、中斷的等待 %llu 次、換人 %llu 次；訊號 %llu（計時器 %llu、中斷線 %llu）、故障 %llu（繼續 %llu）\n", (unsigned long long)steps, (unsigned long long)g_seed,
           (unsigned long long)a.hits, (unsigned long long)a.received, (unsigned long long)a.caps, (unsigned long long)a.aborted, (unsigned long long)a.switches,
           (unsigned long long)a.signals, (unsigned long long)a.timers, (unsigned long long)a.lines, (unsigned long long)a.faults, (unsigned long long)a.retried);
    size_t edges = 0;
    for (size_t p = 0; (p = g_spec.find("<transition ", p)) != std::string::npos; ++p) ++edges;
    printf("  thread.scxml：%zu 條轉移走過 %zu 條\n", edges, g_walked.size());
    { // 核心自己出錯：停機
        arch::Context c{};
        bool halted = false;
        try { trap::fault(c, {Fault::Read, false, "test", 0, 0}); } catch (Halted&) { halted = true; }
        if (!halted || !g_trap.c->is("panic")) { printf("失敗：核心出錯沒有停機\n"); return 1; }
    }
    size_t trap_edges = 0;
    for (size_t p = 0; (p = g_trap_spec.find("<transition ", p)) != std::string::npos; ++p) ++trap_edges;
    printf("  trap.scxml：%zu 條轉移走過 %zu 條\n", trap_edges, g_trap_walked.size());
    printf("  同時來的中斷線：一條 %llu 次、兩條 %llu 次、三條 %llu 次\n", (unsigned long long)a.together[1], (unsigned long long)a.together[2], (unsigned long long)a.together[3]);
    if (steps >= 20000 && !(a.together[2] && a.together[3])) { printf("失敗：沒有測到同時來好幾條線\n"); return 1; }
    if (steps >= 20000 && g_trap_walked.size() != trap_edges) { printf("失敗：有轉移從來沒走過\n"); return 1; }
    if (steps >= 20000 && g_walked.size() != edges) { printf("失敗：有轉移從來沒走過\n"); return 1; }
    return a.hits < steps / 100 || b.hits;
}
