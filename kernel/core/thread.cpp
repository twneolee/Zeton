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
Thread g_kmod; // 不是從 Untyped 來的；階段二 kmod 消失後就沒有了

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

bool can_run(const Thread* t) { return t == &g_kmod || t->vspace.type == abi::Type::AddressSpace; }

void arm() { // 同級有人在等，才需要在時間片結束時醒來
    Thread* t = g_root.current;
    if (t == &g_kmod || !g_root.ready[t->prio].head) return;
    if (g_root.alarm > g_root.slice_end) sched::set_alarm(g_root.slice_end);
}
} // namespace

namespace sched {

void init() {
    g_kmod.type = uint8_t(abi::Type::Thread);
    g_kmod.state = ThreadState::Running;
    g_root.current = &g_kmod;
    g_root.alarm = kNever;
    arch::set_trap_frame(&g_kmod.ctx);
}
bool is_kmod(const Thread* t) { return t == &g_kmod; }
Thread* current() { return g_root.current; }

void set_alarm(uint64_t deadline) {
    g_root.alarm = deadline;
    arch::set_alarm(deadline);
}

void on_timer() {
    g_root.alarm = kNever;
    if (g_root.current && g_root.current != &g_kmod && arch::now() >= g_root.slice_end) g_root.resched = 1;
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
        n = g_root.ready[top_prio()].head; // kmod 不是在跑就是在佇列裡，所以一定找得到
        pull(n);
        if (can_run(n)) break;
        n->state = ThreadState::Inactive;
    }
    n->state = ThreadState::Running;
    g_root.current = n;
    aspace::activate(n == &g_kmod ? nullptr : &n->vspace); // kmod 不留著使用者的位址空間：野指標才抓得到
    start_slice(t ? t->prio : -1, n, n == direct);
}

} // namespace sched

namespace thread {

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
        arch::ctx_d(t->ctx) = uint64_t(abi::Status::Aborted); // 之後又 Resume 的話，那次呼叫就是被打斷了
    }
    t->state = why; // 正在跑的：sched::leave 會換人
}

void ready(Thread* t) {
    push(t, false);
    if (g_root.current && t->prio == g_root.current->prio && g_root.current != &g_kmod) arm();
}

void ready_front(Thread* t) { push(t, true); }

void destroyed(Thread* t) {
    stop(t, ThreadState::Inactive);
    ipc::drop_caller(t);
    if (g_root.current == t) g_root.current = nullptr;
    if (g_root.init_thread == t) { g_root.init_thread = nullptr; g_root.init_lost = 1; g_root.wake = 1; }
    cap::drop(&t->cspace); // 最多再銷毀一個 CNode（排進佇列）、一個位址空間：不會一層層遞迴
    cap::drop(&t->vspace);
    cap::drop(&t->fault_ep);
}

void fault(Thread* t, arch::Context& c, const FaultInfo& f) {
    static const char* const kinds[] = {"read", "write", "exec", "illegal", "other", "break", "arith", "fpu"};
    t->fault_pc = arch::ctx_pc(c);
    t->fault_addr = f.addr;
    t->fault_code = f.code;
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
    stop(t, ThreadState::Faulted); // 有故障端點時送 IPC：S6
    if (t == g_root.init_thread) { g_root.init_lost = 1; g_root.wake = 1; }
}

cap::Status configure(Thread* t, cap::CapSlot* cnode, cap::CapSlot* as, cap::CapSlot* ep) {
    using cap::Status;
    if (t->state != ThreadState::Inactive && t->state != ThreadState::Faulted) return Status::SlotBusy;
    if (!cnode || cnode->type != abi::Type::CNode || !as || as->type != abi::Type::AddressSpace) return Status::BadCap;
    if (ep && ep->type != abi::Type::Endpoint) return Status::BadCap;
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
    arch::ctx_init_user(t->ctx, pc, sp, arg);
    t->state = ThreadState::Inactive;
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
