// 同步 IPC（core/ipc.cpp、syscall.cpp）的主機端測試
//   ipc_test [步數] [種子]
// 1. 同一串隨機操作跑兩遍，一遍開快速路徑、一遍關掉：每一步之後的整個狀態（每條執行緒的暫存器、狀態、
//    佇列順序、時間片、鬧鐘）都要一樣。
// 2. 不變量：佇列和狀態對得上、欠回覆的關係兩邊一致、死掉的端點上沒有人。
// 3. 訊息：收到的一定是某人送出、還沒被收過的那一則，七個字都對。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <set>
#include <unordered_map>
#include <vector>
#include <zeton/aspace.h>
#include <zeton/ipc.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>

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
namespace zeton::klog { void puts(const char*) {} void hex(uint64_t) {} void dec(uint64_t) {} }
static uint64_t g_now, g_alarm, g_active_root;
extern "C" void zeton_guard_fail() {}
namespace zeton::arch {
uint64_t now() { return g_now; }
void set_alarm(uint64_t d) { g_alarm = d; }
void tlb_sync_new() {}
void sync_icache(const void*, uint64_t) {}
void set_trap_frame(Context*) {}
void activate_aspace(uint64_t root, uint32_t) { g_active_root = root; }
void tlb_flush_page(uint32_t, uint64_t, bool) {}
void tlb_flush_aspace(uint32_t, bool) {}
uint32_t port_in(uint16_t, unsigned) { return 0; }
void port_out(uint16_t, unsigned, uint32_t) {}
void early_console_putc(char) {}
}

static uint64_t g_slow; // 走一般路徑的次數
arch::Context* zeton::trap_syscall(arch::Context& c) { // 和 core/trap.cpp 的一樣
    ++g_slow;
    syscall(c);
    sched::leave();
    return &g_root.current->ctx;
}

static uint64_t g_step, g_seed;
#define CHECK(c) do { if (!(c)) { printf("失敗 種子 %llu 第 %llu 步（快速路徑%s）：%s（第 %d 行）\n", (unsigned long long)g_seed, (unsigned long long)g_step, g_root.no_fast_ipc ? "關" : "開", #c, __LINE__); std::abort(); } } while (0)

constexpr int kThreads = 8, kEps = 3;
constexpr uint64_t kThreadAt = 16, kEpAt = 32, kBadged = 40, kAsAt = 60, kFree = 70, kFrames = 100; // 格子
static CapSlot g_top;
static CapSlot* at(uint64_t i) { return cap::slot(&g_top, i); }
static Thread* thr(int i) { return at(kThreadAt + i)->type == Type::Thread ? reinterpret_cast<Thread*>(at(kThreadAt + i)->object) : nullptr; }

static uint64_t mix(uint64_t id, int i) { return (id + uint64_t(i)) * 0x9E3779B97F4A7C15ull; }

struct Run {
    std::mt19937_64 rng;
    std::vector<uint64_t> digests;
    struct Sent { uint32_t call_badge; bool reply; };
    std::unordered_map<uint64_t, Sent> in_flight; // 編號 → 送的時候那個權能的 badge（回覆沒有 badge）
    std::unordered_map<Thread*, bool> expects; // 上一個操作成功的話，暫存器裡應該是一則訊息
    uint64_t next_id = 1, hits = 0, received = 0, caps = 0, aborted = 0, switches = 0;
    uint64_t rnd(uint64_t n) { return rng() % n; }

    void make_thread(int i) {
        CHECK(cap::retype(at(2), Type::Thread, 0, &g_top, kThreadAt + i, 1) == Status::Ok || at(kThreadAt + i)->type == Type::Thread);
        Thread* t = thr(i);
        CHECK(thread::configure(t, at(1), at(kAsAt + i % 3), nullptr) == Status::Ok);
        CHECK(thread::set_regs(t, 0x400000, 0x500000, 0) == Status::Ok);
        t->prio = uint8_t(1 + rnd(3));
        t->recv_slot = rnd(2) ? uint32_t(kFree + i) : 0;
        expects[t] = false;
        CHECK(thread::resume(t) == Status::Ok);
    }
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
        CHECK(cap::retype(at(2), Type::AddressSpace, 0, &g_top, kAsAt, 3) == Status::Ok);
        CHECK(cap::retype(at(2), Type::Frame, 12, &g_top, kFrames, 4) == Status::Ok);
        cap::mint(at(kFrames + 4), at(kFrames), cap::kRead, 0); // 沒有 G：不能轉送
        for (int i = 0; i < kEps; ++i) make_ep(i);
        for (int i = 0; i < kThreads; ++i) make_thread(i);
        sched::leave();
    }

    void user_op(Thread* t) { // 目前這條執行緒做一個系統呼叫
        arch::Context& c = t->ctx;
        if (expects[t]) {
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
        Op op = ops[rnd(std::size(ops))];
        uint64_t target = rnd(12) ? kBadged + rnd(kEps * 4) : rnd(120);
        if (op == Op::SaveReply) arch::ctx_mr(c, 1) = kFree + 10 + rnd(4);
        if (op == Op::Reply) target = rnd(2) ? 0 : kFree + 10 + rnd(4);
        const bool sends = op == Op::Call || op == Op::ReplyRecv || op == Op::Send || op == Op::TrySend || op == Op::Reply;
        if (op == Op::Call && (at(target)->type != Type::Endpoint)) target = kBadged; // 不要呼叫到核心物件的方法
        if (sends) {
            uint64_t id = next_id++;
            arch::ctx_mr(c, 0) = uint64_t(rnd(30) ? 1 : 0xFFFFFFF0 + rnd(16)) << 32 | 7 | (rnd(8) ? 0 : ipc::kTagCap);
            arch::ctx_mr(c, 1) = id;
            for (int i = 2; i < 8; ++i) arch::ctx_mr(c, i) = mix(id, i);
            if (arch::ctx_mr(c, 0) & ipc::kTagCap) arch::ctx_mr(c, 7) = rnd(10) ? kFrames + rnd(6) : 1000 + rnd(300);
            in_flight[id] = {at(target)->type == Type::Endpoint ? at(target)->badge : 0, op == Op::ReplyRecv || op == Op::Reply}; // 沒送成的也留著：編號不會重複，不影響檢查
        }
        expects[t] = op == Op::Call || op == Op::ReplyRecv || op == Op::Recv || op == Op::TryRecv;
        arch::ctx_d(c) = uint64_t(op) | target << 32;
        const uint64_t slow = g_slow;
        arch::Context* next = ipc::enter(c);
        CHECK(next == &g_root.current->ctx);
        hits += g_slow == slow;
    }

    void outside() { // 別的事：計時器、銷毀、暫停
        int i = int(rnd(kThreads));
        Thread* t = thr(i);
        switch (rnd(11)) {
        case 10: { // 位址空間整個收回：用它的執行緒都不能跑了，等一下重新設定
            if (rnd(4)) break;
            CapSlot* s = at(kAsAt + i % 3);
            while (cap::revoke(s) == Status::Again) {}
            while (cap::del(s) == Status::Again) {}
            break;
        }
        case 0: case 1: case 2: g_now += 40 + rnd(100); break;
        case 3: if (t && (t->state == ThreadState::Inactive || t->state == ThreadState::Faulted)) { if (t->state == ThreadState::Faulted) thread::set_regs(t, 0x400000, 0x500000, 0), expects[t] = false; thread::resume(t); } break;
        case 4: if (t) thread::stop(t, ThreadState::Inactive); break;
        case 5: if (t) thread::stop(t, ThreadState::Faulted); break;
        case 6: while (cap::del(at(kThreadAt + i)) == Status::Again) {} break;
        case 7: { int e = int(rnd(kEps)); if (rnd(2)) while (cap::revoke(at(kEpAt + e)) == Status::Again) {} while (cap::del(at(kEpAt + e)) == Status::Again) {} for (int k = 0; k < 4; ++k) while (cap::del(at(kBadged + e * 4 + k)) == Status::Again) {} break; }
        case 9: { CapSlot *x = at(kFree + 10 + rnd(4)), *y = at(kFree + 10 + rnd(4)); if (x->type == Type::Reply && y->type == Type::Null) CHECK(cap::move(y, x) == Status::Ok); break; }
        case 8: { CapSlot* s = at(kFree + 10 + rnd(5)); while (cap::del(s) == Status::Again) {} break; } // 丟掉 Reply 權能
        }
        if (g_now >= g_alarm) { g_alarm = ~0ull; sched::on_timer(); }
        sched::leave();
        if (!enough_memory()) reset();
        for (int k = 0; k < kThreads; ++k) if (!thr(k) && at(kAsAt + k % 3)->type != Type::Null && !rnd(3)) { make_thread(k); sched::leave(); }
        for (int k = 0; k < kEps; ++k) if (at(kEpAt + k)->type == Type::Null) make_ep(k);
        for (int k = 0; k < 3; ++k) if (at(kAsAt + k)->type == Type::Null && !rnd(3)) cap::retype(at(2), Type::AddressSpace, 0, &g_top, kAsAt + k, 1);
        for (int k = 0; k < kThreads; ++k) {
            Thread* x = thr(k);
            if (!x || x->state != ThreadState::Inactive || x->vspace.type != Type::Null || at(kAsAt + k % 3)->type == Type::Null) continue;
            while (thread::configure(x, at(1), at(kAsAt + k % 3), nullptr) == Status::Again) {}
            CHECK(x->vspace.type == Type::AddressSpace && thread::set_regs(x, 0x400000, 0x500000, 0) == Status::Ok);
            expects[x] = false;
            thread::resume(x);
        }
        sched::leave();
    }

    int index(const Thread* t) { if (!t) return -1; if (sched::is_kmod(t)) return 99; for (int i = 0; i < kThreads; ++i) if (thr(i) == t) return i; CHECK(!"指到不存在的執行緒"); return -2; }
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
        for (int p = 0; p < 64; ++p) for (Thread* t = g_root.ready[p].head; t; t = t->next) { CHECK(t->state == ThreadState::Ready && queued.insert(t).second); add(uint64_t(index(t)) << 16 | uint64_t(p)); }
        for (int i = 0; i < kThreads; ++i) {
            Thread* t = thr(i);
            add(t ? uint64_t(t->state) + 1 : 0);
            if (!t) continue;
            const bool waits = t->state == ThreadState::SendWait || t->state == ThreadState::RecvWait;
            CHECK(waits == bool(t->waiting_on) && (!waits || queued.count(t)));
            CHECK((t->state == ThreadState::ReplyWait) == (t->replier || t->reply_cap) && !(t->replier && t->reply_cap));
            if (t->replier) CHECK(t->replier->caller == t);
            if (t->caller) CHECK(t->caller->replier == t && t->caller->state == ThreadState::ReplyWait);
            if (t->reply_cap) CHECK(t->reply_cap->type == Type::Reply && t->reply_cap->object == reinterpret_cast<uint64_t>(t));
            CHECK((t->state == ThreadState::Running) == (g_root.current == t));
            add(t->prio); add(uint64_t(index(t->caller))); add(uint64_t(index(t->replier)));
            for (size_t k = 0; k < sizeof(t->ctx) / 8; ++k) add(reinterpret_cast<uint64_t*>(&t->ctx)[k]);
        }
        for (int i = 0; i < 4; ++i) { CapSlot* s = at(kFree + 10 + i); if (s->type == Type::Reply) CHECK(reinterpret_cast<Thread*>(s->object)->reply_cap == s); }
        Thread* c = g_root.current;
        CHECK(sched::is_kmod(c) || !g_root.ready[c->prio].head || g_root.alarm <= g_root.slice_end); // 同級有人在等，時間到一定會醒
        CHECK(63 - __builtin_clzll(g_root.ready_bits | 1) <= c->prio);
        CHECK(g_active_root == (sched::is_kmod(c) ? 0 : mm::v2p(reinterpret_cast<void*>(c->vspace.object))) || (sched::is_kmod(c) && !g_root.active_aspace));
        add(uint64_t(index(c))); add(g_root.slice_end); add(g_alarm); add(g_now);
        digests.push_back(h);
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
        rng.seed(g_seed);
        sched::init();
        reset();
        for (g_step = 1; g_step <= steps; ++g_step) {
            const Thread* before = g_root.current;
            g_now += rnd(4);
            if (g_now >= g_alarm) { g_alarm = ~0ull; sched::on_timer(); sched::leave(); }
            else if (sched::is_kmod(g_root.current) || !rnd(12)) outside();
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
    static Run a, b;
    a.go(steps, true);
    b.go(steps, false);
    for (uint64_t i = 0; i < steps; ++i)
        if (a.digests[i] != b.digests[i]) { printf("失敗 種子 %llu：快速路徑和一般路徑在第 %llu 步結果不同\n", (unsigned long long)g_seed, (unsigned long long)i + 1); return 1; }
    printf("通過 %llu 步 × 2（種子 %llu）：快速路徑 %llu 次、收到 %llu 則、轉送權能 %llu 個、中斷的等待 %llu 次、換人 %llu 次\n", (unsigned long long)steps, (unsigned long long)g_seed,
           (unsigned long long)a.hits, (unsigned long long)a.received, (unsigned long long)a.caps, (unsigned long long)a.aborted, (unsigned long long)a.switches);
    return a.hits < steps / 100 || b.hits;
}
