// Zeton — 同步 IPC（說明見 zeton/ipc.h）
#include <zeton/aspace.h>
#include <zeton/ipc.h>
#include <zeton/root.h>

namespace zeton::ipc {

namespace {
using abi::Op, abi::Status, abi::Type;
using cap::CapSlot;

// 正在等的人醒來時，D 裡的狀態和 badge
void finish(Thread* t, Status s, uint32_t badge = 0) { arch::ctx_d(t->ctx) = uint64_t(s) | uint64_t(badge) << 32; }

void enqueue(Endpoint* e, Thread* t, bool receiving) {
    e->receiving = receiving;
    t->waiting_on = e;
    t->next = nullptr;
    t->prev = e->tail;
    (e->tail ? e->tail->next : e->head) = t;
    e->tail = t;
}
void unqueue(Thread* t) {
    Endpoint* e = t->waiting_on;
    (t->prev ? t->prev->next : e->head) = t->next;
    (t->next ? t->next->prev : e->tail) = t->prev;
    t->next = t->prev = nullptr;
    t->waiting_on = nullptr;
}

inline void copy_message(arch::Context& to, arch::Context& from) {
    for (int i = 0; i < 8; ++i) arch::ctx_mr(to, i) = arch::ctx_mr(from, i);
}

// 把訊息交給 to，連同帶著的權能
void transfer(Thread* from, Thread* to, uint32_t badge) {
    if (from->faulting) {
        const uint64_t m[8] = {uint64_t(abi::kLabelFault) << 32 | 5, uint64_t(from->fault_kind), from->fault_pc, from->fault_addr, from->fault_access, from->fault_code, 0, 0};
        for (int i = 0; i < 8; ++i) arch::ctx_mr(to->ctx, i) = m[i];
        return finish(to, Status::Ok, badge);
    }
    copy_message(to->ctx, from->ctx);
    uint64_t& tag = arch::ctx_mr(to->ctx, 0);
    if (tag & kTagCap) {
        uint64_t& mr7 = arch::ctx_mr(to->ctx, 7);
        CapSlot* src = cap::slot(&from->cspace, mr7);
        CapSlot* dst = to->recv_slot ? cap::slot(&to->cspace, to->recv_slot) : nullptr;
        // 沒放成（沒有 G 權利、收的人沒準備格子、那種權能不能複製）訊息照送，MR7 給 0
        bool ok = src && dst && (src->rights & cap::kGrant) && cap::copy(dst, src) == Status::Ok;
        mr7 = ok ? to->recv_slot : 0;
        if (!ok) tag &= ~kTagCap;
    }
    finish(to, Status::Ok, badge);
}

void link(Thread* client, Thread* server) {
    client->replier = server;
    server->caller = client;
}

void link_slow(Thread* client, Thread* server) {
    link(client, server);
    if (client->faulting) server->slow = true; // 回覆它不是抄暫存器
}

void put_signal(Thread* t, uint64_t word) {
    arch::ctx_mr(t->ctx, 0) = uint64_t(abi::kLabelSignal) << 32 | 1;
    arch::ctx_mr(t->ctx, 1) = word;
    for (int i = 2; i < 8; ++i) arch::ctx_mr(t->ctx, i) = 0;
    finish(t, Status::Ok);
}
Notification* pending(const Thread* t) { // 綁定的 Notification，而且有訊號還沒收
    auto* n = t->ntfn.type == Type::Notification ? reinterpret_cast<Notification*>(t->ntfn.object) : nullptr;
    return n && n->word ? n : nullptr;
}

void block(Thread* t, ThreadState why) { t->state = why; } // 目前這條；離開核心時會換人

// 對方馬上會被等：排到同級的最前面，直接接手，時間片也接著用
void wake_next(Thread* t) {
    thread::ready_front(t);
    g_root.handoff = t;
}

Status send(Thread* self, Endpoint* e, uint32_t badge, bool calling, bool wait) {
    if (e->head && e->receiving) {
        Thread* r = e->head;
        unqueue(r);
        transfer(self, r, badge);
        if (calling) {
            link_slow(self, r);
            block(self, ThreadState::ReplyWait);
            wake_next(r);
        } else thread::ready(r);
        return Status::Ok;
    }
    if (!wait) return Status::WouldBlock;
    self->badge = badge;
    self->calling = calling;
    enqueue(e, self, false);
    block(self, ThreadState::SendWait);
    return Status::Ok;
}

Status recv(Thread* self, Endpoint* e, bool wait) {
    drop_caller(self); // 還欠著回覆就又來收：不會回了
    self->slow = false;
    if (Notification* n = pending(self)) { // 訊號先收
        put_signal(self, n->word);
        n->word = 0;
        return Status::Ok;
    }
    if (e->head && !e->receiving) {
        Thread* s = e->head;
        unqueue(s);
        transfer(s, self, s->badge); // 狀態和 badge 直接寫進 self 的 D
        if (s->calling) {
            s->state = ThreadState::ReplyWait;
            link_slow(s, self);
        } else {
            finish(s, Status::Ok);
            thread::ready(s);
        }
        return Status::Ok;
    }
    if (!wait) return Status::WouldBlock;
    enqueue(e, self, true);
    block(self, ThreadState::RecvWait);
    return Status::Ok;
}

// 在 Notification 上收。欠著的回覆不受影響：處理請求到一半可以等中斷
Status recv_signal(Thread* self, Notification* n, bool wait) {
    if (n->word) {
        put_signal(self, n->word);
        n->word = 0;
        return Status::Ok;
    }
    if (!wait) return Status::WouldBlock;
    enqueue(n, self, true);
    block(self, ThreadState::RecvWait);
    return Status::Ok;
}

// 回覆 client（它在 ReplyWait，已經和 self 或 Reply 權能斷開）
void answer(Thread* self, Thread* client, bool then_wait) {
    if (client->faulting) { // 暫存器是故障現場，訊息只決定要不要繼續
        const uint64_t label = arch::ctx_mr(self->ctx, 0) >> 32, pc = arch::ctx_mr(self->ctx, 1);
        client->faulting = false;
        if (label > abi::kFaultResumeAt || (label == abi::kFaultResumeAt && pc >= abi::kUserTop)) {
            client->state = ThreadState::Faulted; // 已經離開所有的佇列
            return thread::give_up(client);
        }
        if (label == abi::kFaultResumeAt) arch::ctx_set_pc(client->ctx, pc);
    } else transfer(self, client, 0);
    if (then_wait) wake_next(client);
    else thread::ready(client);
}

Thread* take_caller(Thread* self) {
    Thread* c = self->caller;
    if (c) c->replier = nullptr;
    self->caller = nullptr;
    return c;
}

void abort(Thread* t) {
    if (t->faulting) { // 負責它的人不見了
        t->state = ThreadState::Faulted;
        return thread::give_up(t);
    }
    finish(t, Status::Aborted);
    thread::ready(t);
}


// 接手的人在別的位址空間，或優先權不同。另外寫是為了讓 fast 裡沒有一般的函式呼叫，不用存暫存器
[[gnu::noinline]] arch::Context* switch_over(Thread* self, Thread* to) {
    if (self->prio != to->prio) sched::handoff(self, to);
    aspace::activate(&to->vspace);
    return &to->ctx;
}
} // namespace

// 每次 IPC 都走這裡，指令數由 J.A.R.V.I.S 的 emulator/tests/zeton-mm.test.mjs 量（連同進出核心，200 條以內）
// Call、ReplyRecv 最常見的情況。回傳接著要跑的那條的 Context；nullptr = 做不到，什麼都沒改
[[gnu::always_inline]] static inline arch::Context* fast(arch::Context& c) {
    KernelRoot& r = g_root;
    Thread* self = r.current;
    const uint64_t d = arch::ctx_d(c), tag = arch::ctx_mr(c, 0);
    const uint32_t index = uint32_t(d >> 32);
    const Op op = Op(uint8_t(d));
    if (op != Op::Call && op != Op::ReplyRecv) return nullptr;
    const CapSlot& table = self->cspace;
    if (table.type != Type::CNode || index >> table.size_bits || r.dying || (r.resched | r.no_fast_ipc)) [[unlikely]] return nullptr;
    const CapSlot& ec = reinterpret_cast<const CapSlot*>(table.object)[index];
    if (ec.type != Type::Endpoint || (tag & kTagCap) || tag >> 32 >= kReservedLabel) [[unlikely]] return nullptr;
    auto* e = reinterpret_cast<Endpoint*>(ec.object);
    Thread* to;
    if (op == Op::Call) {
        to = e->head;
        if (!(ec.rights & cap::kWrite) || !to || !e->receiving) [[unlikely]] return nullptr;
    } else {
        to = self->caller;
        if (!(ec.rights & cap::kRead) || !to || self->slow || (e->head && !e->receiving)) [[unlikely]] return nullptr;
    }
    // 對方要是所有能跑的裡面最優先的（同級可以），而且真的能跑
    const uint64_t rivals = r.ready_bits >> to->prio; // 1 = 只有同級的在等
    if (rivals > 1 || to->vspace.type != Type::AddressSpace) [[unlikely]] return nullptr;

    // ---- 從這裡起一定做得完 ----
    copy_message(to->ctx, c);
    if (op == Op::Call) {
        arch::ctx_d(to->ctx) = uint64_t(ec.badge) << 32; // Status::Ok
        Thread* next = to->next; // 排第一個的離開佇列：比 unqueue 少一半指令
        e->head = next;
        (next ? next->prev : e->tail) = nullptr;
        to->next = nullptr;
        to->waiting_on = nullptr;
        link(self, to);
        self->state = ThreadState::ReplyWait;
    } else {
        arch::ctx_d(to->ctx) = 0;
        to->replier = nullptr;
        self->caller = nullptr;
        enqueue(e, self, true);
        self->state = ThreadState::RecvWait;
    }
    to->state = ThreadState::Running;
    r.current = to;
    // 同級接手：時間片、同級在等的人都沒變，鬧鐘也就不用動
    if (self->prio != to->prio || aspace::ref_of(to->vspace) != r.active_aspace) return switch_over(self, to);
    return &to->ctx;
}

arch::Context* enter(arch::Context& c) {
    ZETON_TRAP("syscall");
    if (arch::Context* next = fast(c)) [[likely]] { ZETON_TRAP("fast"); return next; }
    return trap::syscall(c); // 尾端呼叫：快速路徑不用存任何東西
}

Status slow(Thread* self, Op op, uint32_t index) {
    arch::Context& c = self->ctx;
    CapSlot* s = cap::slot(&self->cspace, index);
    const uint64_t tag = arch::ctx_mr(c, 0);
    const bool sends = op != Op::Recv && op != Op::TryRecv && op != Op::SaveReply;
    if (sends && tag >> 32 >= kReservedLabel) return Status::BadArg; // 不然誰都能假造核心的訊號、故障訊息

    if (op == Op::SaveReply) {
        CapSlot* dst = cap::slot(&self->cspace, arch::ctx_mr(c, 1));
        if (!dst || !self->caller) return Status::BadArg;
        if (dst->type != Type::Null) return Status::SlotBusy;
        Thread* client = take_caller(self);
        cap::put_root(dst, Type::Reply, reinterpret_cast<uint64_t>(client), 0);
        client->reply_cap = dst;
        return Status::Ok;
    }
    if (op == Op::Reply) {
        Thread* client;
        if (index) {
            if (!s || s->type != Type::Reply) return Status::BadCap;
            client = reinterpret_cast<Thread*>(s->object);
            client->reply_cap = nullptr; // 用一次就消失；先斷開，丟掉權能時才不會當成放棄回覆
            cap::drop(s);
        } else {
            client = take_caller(self);
            if (!client) return Status::Aborted; // 沒有人在等（已經被銷毀，或本來就沒有）
        }
        answer(self, client, false);
        return Status::Ok;
    }
    if (!s || s->type == Type::Null) return Status::BadCap;
    if (s->type == Type::Notification) {
        auto* n = reinterpret_cast<Notification*>(s->object);
        if (op == Op::Send || op == Op::TrySend) {
            const uint64_t bits = s->badge ? s->badge : arch::ctx_mr(c, 1);
            if (!(s->rights & cap::kWrite)) return Status::BadRights;
            if (!bits) return Status::BadArg;
            signal(n, bits);
            return Status::Ok;
        }
        if (op != Op::Recv && op != Op::TryRecv) return Status::BadOp;
        return s->rights & cap::kRead ? recv_signal(self, n, op == Op::Recv) : Status::BadRights;
    }
    if (s->type != Type::Endpoint) return Status::BadOp;
    if ((op != Op::Recv && op != Op::TryRecv && op != Op::ReplyRecv && !(s->rights & cap::kWrite)) ||
        ((op == Op::Recv || op == Op::TryRecv || op == Op::ReplyRecv) && !(s->rights & cap::kRead))) return Status::BadRights;
    auto* e = reinterpret_cast<Endpoint*>(s->object);
    switch (op) {
    case Op::Call: return send(self, e, s->badge, true, true);
    case Op::Send: return send(self, e, s->badge, false, true);
    case Op::TrySend: return send(self, e, s->badge, false, false);
    case Op::Recv: return recv(self, e, true);
    case Op::TryRecv: return recv(self, e, false);
    case Op::ReplyRecv: {
        if (Thread* client = take_caller(self)) answer(self, client, !(e->head && !e->receiving) && !pending(self));
        return recv(self, e, true); // 帶來的權能可能讓 e 消失嗎？不會：這一步只複製，不刪除
    }
    default: return Status::BadOp;
    }
}

void signal(Notification* n, uint64_t bits) {
    Thread* t = n->head;
    if (!t && n->bound && n->bound->state == ThreadState::RecvWait && n->bound->waiting_on->type == uint8_t(Type::Endpoint)) t = n->bound;
    bits |= n->word;
    if (!t) {
        n->word = bits;
        if (n->bound) n->bound->slow = true;
        return;
    }
    n->word = 0;
    unqueue(t);
    put_signal(t, bits);
    thread::ready(t);
}

void unbound(Notification* n) {
    if (n->bound && n->bound->ntfn.type == Type::Null) n->bound = nullptr;
}

bool send_fault(Thread* t) {
    if (t->fault_ep.type != Type::Endpoint) return false;
    t->faulting = true;
    send(t, reinterpret_cast<Endpoint*>(t->fault_ep.object), t->fault_ep.badge, true, true);
    return true;
}

void created(CapSlot* s) { *reinterpret_cast<uint8_t*>(s->object) = uint8_t(s->type); }

void destroyed(Endpoint* e) {
    while (Thread* t = e->head) {
        unqueue(t);
        abort(t);
    }
}

void drop_caller(Thread* t) {
    if (Thread* c = take_caller(t)) abort(c);
}

void reply_gone(const CapSlot& c) {
    auto* t = reinterpret_cast<Thread*>(c.object);
    if (!t->reply_cap) return; // 正常回覆，或它自己先走了
    t->reply_cap = nullptr;
    abort(t);
}
void reply_moved(CapSlot* s) { reinterpret_cast<Thread*>(s->object)->reply_cap = s; }

void cancel(Thread* t) {
    if (t->waiting_on) unqueue(t);
    if (t->replier) {
        t->replier->caller = nullptr;
        t->replier = nullptr;
    }
    if (CapSlot* s = t->reply_cap) {
        t->reply_cap = nullptr;
        cap::drop(s);
    }
}

} // namespace zeton::ipc
