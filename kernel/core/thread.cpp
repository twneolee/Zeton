// Zeton — 執行緒與排程（說明見 zeton/thread.h）
// 這裡的函式都要關著中斷呼叫（系統呼叫、中斷裡本來就是）
#include <zeton/aspace.h>
#include <zeton/ipc.h>
#include <zeton/klog.h>
#include <zeton/root.h>
#include <zeton/thread.h>

namespace zeton {

namespace {
constexpr uint64_t kNever = ~0ull;
Thread g_idle; // 不是從 Untyped 來的

void push(Thread* t, bool front) {
    Queue& q = g_root.ready[t->prio];
    if (front) {
        t->prev = nullptr;
        t->next = q.head;
        (q.head ? q.head->prev : q.tail) = t;
        q.head = t;
    } else {
        t->next = nullptr;
        t->prev = q.tail;
        (q.tail ? q.tail->next : q.head) = t;
        q.tail = t;
    }
    g_root.ready_bits |= 1ull << t->prio;
    t->state = ThreadState::Ready;
}

void pull(Thread* t) {
    Queue& q = g_root.ready[t->prio];
    (t->prev ? t->prev->next : q.head) = t->next;
    (t->next ? t->next->prev : q.tail) = t->prev;
    t->next = t->prev = nullptr;
    if (!q.head) g_root.ready_bits &= ~(1ull << t->prio);
}

int top_prio() { // 沒有就 -1
    uint64_t b = g_root.ready_bits;
    if (!b) return -1;
    int n = 0;
    for (int s = 32; s; s >>= 1)
        if (b >> s) { b >>= s; n += s; }
    return n;
}

bool can_run(const Thread* t) { return t == &g_idle || t->vspace.type == abi::Type::AddressSpace; }

void arm() { // 最近的計時器；同級有人在等，才需要在時間片結束時醒來
    const Thread* t = g_root.current;
    uint64_t want = g_root.timers ? g_root.timers->timer_at : kNever;
    if (t != &g_idle && g_root.ready[t->prio].head && g_root.slice_end < want) want = g_root.slice_end;
    if (want != kNever) sched::set_alarm(want);
}

void timer_remove(Thread* t) {
    if (!t->timer_at) return;
    (t->timer_prev ? t->timer_prev->timer_next : g_root.timers) = t->timer_next;
    if (t->timer_next) t->timer_next->timer_prev = t->timer_prev;
    t->timer_next = t->timer_prev = nullptr;
    t->timer_at = 0;
}
void print_fault(const Thread* t) {
    static const char* const kinds[] = {"?", "?", "illegal", "break", "arith", "fpu", "other"};
    static const char* const access[] = {"?", "read", "write", "exec"};
    klog::puts("[fault] thread ");
    klog::dec(t->id);
    klog::puts(": ");
    klog::puts(t->fault_kind == abi::FaultKind::Page ? access[t->fault_access & 3] : kinds[uint32_t(t->fault_kind)]);
    klog::puts("  addr=");
    klog::hex(t->fault_addr);
    klog::puts("  pc=");
    klog::hex(t->fault_pc);
    klog::puts("  code=");
    klog::hex(t->fault_code);
    klog::puts("\n");
}

// z-init 有主、備兩隻，共用 root 權能表；認得出「z-init 的執行緒」靠的就是這張表。
// 有一條停下來時才檢查：一條能跑的都沒有了，就沒有人能再做任何事（init::lost）。要看過整張表，但很少發生
bool is_init(const Thread* t) { return t->cspace.type == abi::Type::CNode && g_root.root_cnode && t->cspace.object == g_root.root_cnode->object; }
void init_stopped() {
    if (g_root.init_lost) return;
    for (int pass = 0; pass < 2; ++pass) // 第二輪：都死了，把沒有人處理的故障印出來
        for (uint64_t i = 0; i < 1ull << g_root.root_cnode->size_bits; ++i) {
            const cap::CapSlot* s = cap::slot(g_root.root_cnode, i);
            if (s->type != abi::Type::Thread) continue;
            auto* t = reinterpret_cast<Thread*>(s->object);
            if (!is_init(t)) continue;
            if (pass) { if (t->faulting) print_fault(t); continue; }
            if (t->state != ThreadState::Inactive && t->state != ThreadState::Faulted && !t->faulting) return;
        }
    g_root.init_lost = 1;
    g_root.wake = 1;
}
} // namespace

namespace sched {

void init() {
    g_idle.type = uint8_t(abi::Type::Thread);
    g_idle.state = ThreadState::Running;
    g_root.current = &g_idle;
    g_root.alarm = kNever;
    arch::set_trap_frame(&g_idle.ctx);
}
bool is_idle(const Thread* t) { return t == &g_idle; }
Thread* current() { return g_root.current; }

void set_alarm(uint64_t deadline) {
    if (deadline >= g_root.alarm) return;
    g_root.alarm = deadline;
    arch::set_alarm(deadline);
}

void on_timer() {
    g_root.alarm = kNever; // 還沒到期的，離開核心時 arm 會再設
    const uint64_t t = arch::now();
    if (g_root.current && g_root.current != &g_idle && t >= g_root.slice_end) g_root.resched = 1;
    while (Thread* w = g_root.timers) {
        if (w->timer_at > t) break;
        timer_remove(w);
        if (w->ntfn.type == abi::Type::Notification) ipc::signal(reinterpret_cast<ipc::Notification*>(w->ntfn.object), w->timer_bits);
    }
}
void yield() { g_root.resched = 1; }
void kick() { set_alarm(arch::now()); }

namespace {
// 直接接手的同級執行緒用剩下的時間片。不然兩條互相呼叫的執行緒每次都拿到新的一段，同級的第三條永遠輪不到
void start_slice(int old_prio, Thread* n, bool handoff) {
    if (!handoff || old_prio != n->prio) g_root.slice_end = arch::now() + g_root.slice;
    arm();
}
} // namespace

void handoff(Thread* from, Thread* to) { start_slice(from->prio, to, true); }

void leave() {
    Thread* t = g_root.current; // nullptr = 剛剛被銷毀
    if (!t) aspace::activate(nullptr);
    const bool rotate = g_root.resched;
    const Thread* direct = g_root.handoff;
    g_root.resched = 0;
    g_root.handoff = nullptr;
    if (t && t->state == ThreadState::Running && !can_run(t)) t->state = ThreadState::Inactive; // 位址空間被撤銷了
    if (t && t->state == ThreadState::Running) {
        int top = top_prio();
        if (top < t->prio || (top == t->prio && !rotate)) {
            if (rotate) g_root.slice_end = arch::now() + g_root.slice; // 同級沒有別人：再給一段
            return arm();
        }
        push(t, top > t->prio && !rotate); // 被搶走的排回最前面，輪到換人的排最後
    }
    Thread* n;
    for (;;) {
        n = g_root.ready[top_prio()].head; // idle 不是在跑就是在佇列裡，所以一定找得到
        pull(n);
        if (can_run(n)) break;
        n->state = ThreadState::Inactive;
    }
    n->state = ThreadState::Running;
    g_root.current = n;
    if (g_root.no_fast_ipc & 2) arch::step_mode(n->step);
    aspace::activate(n == &g_idle ? nullptr : &n->vspace); // idle 不留著使用者的位址空間：野指標才抓得到
    start_slice(t ? t->prio : -1, n, n == direct);
}

} // namespace sched

namespace thread {

namespace {
// 有人在單步時，換執行緒都走一般路徑（sched::leave）：快速路徑不會去管單步的開關
void step_flag(Thread* t, bool on) {
    if (t->step == on) return;
    t->step = on;
    g_root.steps += on ? 1 : ~0u;
    g_root.no_fast_ipc = (g_root.no_fast_ipc & ~2u) | (g_root.steps ? 2 : 0);
    if (!g_root.steps) arch::step_mode(false);
}
} // namespace

void created(cap::CapSlot* s) {
    auto* t = reinterpret_cast<Thread*>(s->object);
    t->type = uint8_t(abi::Type::Thread);
    t->version = 1;
    t->prio = 1;
    t->id = ++g_root.thread_ids;
}

void stop(Thread* t, ThreadState why) {
    if (t->state == ThreadState::Ready) pull(t);
    if (t->state == ThreadState::SendWait || t->state == ThreadState::RecvWait || t->state == ThreadState::ReplyWait) {
        ipc::cancel(t);
        if (t->faulting) { // 沒有人會回覆了；暫存器是故障現場，留給人看
            t->faulting = false;
            why = ThreadState::Faulted;
        } else arch::ctx_d(t->ctx) = uint64_t(abi::Status::Aborted); // 之後又 Resume 的話，那次呼叫就是被打斷了
    }
    t->state = why; // 正在跑的：sched::leave 會換人
}

void ready(Thread* t) {
    push(t, false);
    if (g_root.current && t->prio == g_root.current->prio && g_root.current != &g_idle) arm();
}

void ready_front(Thread* t) { push(t, true); }

void destroyed(Thread* t) {
    stop(t, ThreadState::Inactive);
    timer_remove(t);
    step_flag(t, false);
    ipc::drop_caller(t);
    if (g_root.current == t) g_root.current = nullptr;
    const bool init = is_init(t);
    cap::drop(&t->cspace); // 最多再銷毀一個 CNode（排進佇列）、一個位址空間：不會一層層遞迴
    cap::drop(&t->vspace);
    cap::drop(&t->fault_ep);
    cap::drop(&t->ntfn);
    if (init) init_stopped();
}

void fault(Thread* t, arch::Context& c, const FaultInfo& f) {
    static const char* const kinds[] = {"read", "write", "exec", "illegal", "other", "break", "arith", "fpu"};
    if (t->step) { step_flag(t, false); arch::ctx_step(c, false); } // 跑完那一條了，或那一條故障了
    t->fault_pc = arch::ctx_pc(c);
    t->fault_addr = f.addr;
    t->fault_code = f.code;
    using abi::FaultKind;
    static const FaultKind abi_kinds[] = {FaultKind::Page, FaultKind::Page, FaultKind::Page, FaultKind::Illegal, FaultKind::Other, FaultKind::Break, FaultKind::Arith, FaultKind::Fpu};
    t->fault_kind = abi_kinds[uint32_t(f.kind)];
    t->fault_access = f.kind <= Fault::Exec ? uint8_t(f.kind) + 1 : 0;
    if (ipc::send_fault(t)) { // 有人負責：由它決定要不要說
        if (is_init(t)) init_stopped(); // 除非負責的人自己也死了
        return;
    }
    klog::puts("[fault] thread ");
    klog::dec(t->id);
    klog::puts(": ");
    klog::puts(kinds[uint32_t(f.kind)]);
    klog::puts(" (");
    klog::puts(f.name);
    klog::puts(")  addr=");
    klog::hex(f.addr);
    klog::puts("  pc=");
    klog::hex(t->fault_pc);
    klog::puts("  code=");
    klog::hex(f.code);
    klog::puts("\n");
    give_up(t);
}

void give_up(Thread* t) {
    t->faulting = false;
    stop(t, ThreadState::Faulted);
    if (is_init(t)) init_stopped();
}

cap::Status bind(Thread* t, cap::CapSlot* src) {
    using cap::Status;
    if (cap::busy()) return Status::Again;
    if (!src) { cap::drop(&t->ntfn); return Status::Ok; }
    if (src->type != abi::Type::Notification) return Status::BadCap;
    if (!(src->rights & cap::kRead)) return Status::BadRights;
    auto* n = reinterpret_cast<ipc::Notification*>(src->object);
    if (n->bound) return n->bound == t ? Status::Ok : Status::SlotBusy;
    cap::drop(&t->ntfn);
    Status s = cap::copy(&t->ntfn, src);
    if (s != Status::Ok) return s;
    n->bound = t;
    if (n->word) ipc::signal(n, 0); // 綁定以前就有的
    return s;
}

cap::Status set_timer(Thread* t, uint64_t at, uint64_t bits) {
    if (at && (!bits || t->ntfn.type != abi::Type::Notification)) return cap::Status::BadArg;
    timer_remove(t);
    if (!at) return cap::Status::Ok;
    Thread *prev = nullptr, *next = g_root.timers;
    while (next && next->timer_at <= at) prev = next, next = next->timer_next;
    t->timer_at = at;
    t->timer_bits = bits;
    t->timer_prev = prev;
    t->timer_next = next;
    (prev ? prev->timer_next : g_root.timers) = t;
    if (next) next->timer_prev = t;
    return cap::Status::Ok; // 鬧鐘在離開核心時設
}

cap::Status configure(Thread* t, cap::CapSlot* cnode, cap::CapSlot* as, cap::CapSlot* ep) {
    using cap::Status;
    if (t->state != ThreadState::Inactive && t->state != ThreadState::Faulted) return Status::SlotBusy;
    if (!cnode || cnode->type != abi::Type::CNode || !as || as->type != abi::Type::AddressSpace) return Status::BadCap;
    if (ep && ep->type != abi::Type::Endpoint) return Status::BadCap;
    if (ep && !(ep->rights & cap::kWrite)) return Status::BadRights;
    if (t->cspace.type != abi::Type::Null || t->vspace.type != abi::Type::Null || t->fault_ep.type != abi::Type::Null) {
        cap::drop(&t->cspace); // 舊的可能要清很久（整張 CNode），來源也可能跟著消失：請呼叫者重來一次
        cap::drop(&t->vspace);
        cap::drop(&t->fault_ep);
        return Status::Again;
    }
    Status s = cap::copy(&t->cspace, cnode); // 只有這一個可能回 Again
    if (s == Status::Ok) s = cap::copy(&t->vspace, as);
    if (s == Status::Ok && ep) s = cap::copy(&t->fault_ep, ep);
    if (s != Status::Ok) { cap::drop(&t->cspace); cap::drop(&t->vspace); }
    return s;
}

cap::Status set_regs(Thread* t, uint64_t pc, uint64_t sp, uint64_t arg) {
    if (t->state != ThreadState::Inactive && t->state != ThreadState::Faulted) return cap::Status::SlotBusy;
    if (pc >= abi::kUserTop || sp > abi::kUserTop) return cap::Status::BadArg;
    step_flag(t, false);
    arch::ctx_init_user(t->ctx, pc, sp, arg);
    t->state = ThreadState::Inactive;
    return cap::Status::Ok;
}

// ---- 除錯（階段二 §10 的 K1、K2）----
cap::Status read_regs(Thread* t, uint64_t group, uint64_t (&v)[6]) {
    if (group > uint64_t(arch::kRegs - 1) / 6) return cap::Status::BadArg;
    for (int i = 0; i < 6; ++i) {
        const int r = int(group) * 6 + i;
        v[i] = r < arch::kRegs ? arch::ctx_reg(t->ctx, r) : 0;
    }
    return cap::Status::Ok;
}
namespace {
bool parked(const Thread* t) { return t->state == ThreadState::Inactive || t->state == ThreadState::Faulted || t->faulting; }
}
// 全部檢查完才寫：不會只改到一半
cap::Status write_regs(Thread* t, uint64_t group, const uint64_t (&v)[6]) {
    if (group > uint64_t(arch::kRegs - 1) / 6) return cap::Status::BadArg;
    if (!parked(t) || !arch::ctx_is_user(t->ctx)) return cap::Status::SlotBusy;
    const int at = int(group) * 6;
    if (arch::kRegPc >= at && arch::kRegPc < at + 6 && v[arch::kRegPc - at] >= abi::kUserTop) return cap::Status::BadArg;
    for (int i = 0; i < 6 && at + i < arch::kRegs; ++i) arch::ctx_set_reg(t->ctx, at + i, v[i]);
    return cap::Status::Ok;
}
cap::Status set_step(Thread* t, bool on) {
    if (!parked(t) || !arch::ctx_is_user(t->ctx)) return cap::Status::SlotBusy;
    if (!arch::ctx_step(t->ctx, on)) return cap::Status::BadOp;
    step_flag(t, on);
    return cap::Status::Ok;
}

cap::Status resume(Thread* t) {
    if (t->state != ThreadState::Inactive) return cap::Status::SlotBusy;
    if (!can_run(t) || !arch::ctx_is_user(t->ctx)) return cap::Status::BadArg; // 還沒 Configure／SetRegs
    ready(t);
    return cap::Status::Ok;
}

} // namespace thread
} // namespace zeton
