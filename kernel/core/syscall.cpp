// Zeton — 系統呼叫的分派（約定見 zeton/abi.h）
// 核心從不讀寫使用者的記憶體：參數、結果全部走暫存器，所以沒有「檢查完又被改掉」的問題。
#include <zeton/aspace.h>
#include <zeton/ipc.h>
#include <zeton/irq.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>
#include <zeton/thread.h>

namespace zeton {

namespace {
using abi::Method, abi::Op, abi::Status, abi::Type;
using cap::CapSlot;

struct Call {
    arch::Context& c;
    Thread* self;
    CapSlot* target;
    uint64_t arg(int i) const { return arch::ctx_mr(c, i); }
    void ret(int i, uint64_t v) const { arch::ctx_mr(c, i) = v; }
    CapSlot* at(uint64_t i) const { return cap::slot(&self->cspace, i); } // 自己權能表的第 i 格
};

Status untyped(const Call& k, Method m) {
    if (m != Method::Retype) return Status::BadOp;
    CapSlot* dst = k.at(k.arg(3));
    if (!dst || dst->type != Type::CNode) return Status::BadCap;
    if (!(dst->rights & cap::kWrite)) return Status::BadRights;
    if (k.arg(1) > 255 || k.arg(2) > 255) return Status::BadArg;
    return cap::retype(k.target, Type(k.arg(1)), unsigned(k.arg(2)), dst, k.arg(4), k.arg(5));
}

Status cnode(const Call& k, Method m) {
    if (!(k.target->rights & cap::kWrite)) return Status::BadRights;
    CapSlot* dst = cap::slot(k.target, k.arg(1));
    if (!dst) return Status::BadArg;
    if (m == Method::Delete) return cap::del(dst);
    if (m == Method::Revoke) return cap::revoke(dst);
    if (m != Method::Copy && m != Method::Mint && m != Method::Move) return Status::BadOp;
    const CapSlot* from = k.arg(2) ? k.at(k.arg(2)) : k.target;
    if (!from || from->type != Type::CNode) return Status::BadCap;
    if (!(from->rights & (m == Method::Move ? cap::kWrite : cap::kRead))) return Status::BadRights;
    CapSlot* src = cap::slot(from, k.arg(3));
    if (!src) return Status::BadArg;
    if (m == Method::Copy) return cap::copy(dst, src);
    if (m == Method::Move) return cap::move(dst, src);
    if (k.arg(4) > cap::kAllRights || k.arg(5) > 0xFFFFFFFF) return Status::BadArg;
    return cap::mint(dst, src, uint8_t(k.arg(4)), uint32_t(k.arg(5)));
}

Status thread_op(const Call& k, Method m) {
    auto* t = reinterpret_cast<Thread*>(k.target->object);
    if (!(k.target->rights & (m == Method::GetRegs || m == Method::ReadRegs ? cap::kRead : cap::kWrite))) return Status::BadRights;
    switch (m) {
    case Method::Configure: {
        CapSlot* ep = k.arg(3) ? k.at(k.arg(3)) : nullptr;
        if (k.arg(3) && !ep) return Status::BadCap;
        return thread::configure(t, k.at(k.arg(1)), k.at(k.arg(2)), ep);
    }
    case Method::SetRegs: return thread::set_regs(t, k.arg(1), k.arg(2), k.arg(3));
    case Method::GetRegs: {
        uint64_t pc = arch::ctx_pc(t->ctx), sp = arch::ctx_sp(t->ctx);
        k.ret(1, pc);
        k.ret(2, sp);
        k.ret(3, uint64_t(t->faulting ? ThreadState::Faulted : t->state));
        return Status::Ok;
    }
    case Method::ReadRegs: {
        uint64_t v[6];
        const Status r = thread::read_regs(t, k.arg(1), v);
        for (int i = 0; r == Status::Ok && i < 6; ++i) k.ret(i + 1, v[i]);
        return r;
    }
    case Method::WriteRegs: {
        uint64_t v[6];
        for (int i = 0; i < 6; ++i) v[i] = k.arg(i + 2);
        return thread::write_regs(t, k.arg(1), v);
    }
    case Method::SetStep: return k.arg(1) > 1 ? Status::BadArg : thread::set_step(t, k.arg(1));
    case Method::SetPriority:
        if (!k.arg(1) || k.arg(1) > 63) return Status::BadArg; // 0 級只給 idle
        if (k.arg(1) > k.self->prio) return Status::BadRights;
        if (t->state == ThreadState::Ready) {
            thread::stop(t, ThreadState::Inactive);
            t->prio = uint8_t(k.arg(1));
            thread::ready(t);
        } else t->prio = uint8_t(k.arg(1));
        return Status::Ok;
    case Method::Resume: return thread::resume(t);
    case Method::Suspend:
        if (t->state != ThreadState::Faulted) thread::stop(t, ThreadState::Inactive);
        return Status::Ok;
    case Method::SetRecvSlot:
        if (k.arg(1) && !cap::slot(&t->cspace, k.arg(1))) return Status::BadArg;
        t->recv_slot = uint32_t(k.arg(1));
        return Status::Ok;
    case Method::BindNotification: {
        CapSlot* n = k.arg(1) ? k.at(k.arg(1)) : nullptr;
        if (k.arg(1) && !n) return Status::BadCap;
        return thread::bind(t, n);
    }
    case Method::SetTimer: return thread::set_timer(t, k.arg(1), k.arg(2));
    default: return Status::BadOp;
    }
}

Status address_space(const Call& k, Method m) {
    if (!(k.target->rights & cap::kWrite)) return Status::BadRights;
    CapSlot* s = k.at(k.arg(1));
    uint64_t level = 0;
    Status r;
    switch (m) {
    case Method::MapTable: r = aspace::map_table(k.target, s, k.arg(2), level); break;
    case Method::Map:
        if (k.arg(3) > 255 || k.arg(4) > 1) return Status::BadArg;
        r = aspace::map_frame(k.target, s, k.arg(2), uint8_t(k.arg(3)), abi::MapKind(k.arg(4)), level);
        break;
    case Method::Unmap: return aspace::unmap(s);
    default: return Status::BadOp;
    }
    k.ret(1, level);
    return r;
}

Status io_port(const Call& k, Method m) {
    uint64_t port = k.arg(1), width = k.arg(2);
    if (m != Method::PortIn && m != Method::PortOut) return Status::BadOp;
    if (!(k.target->rights & (m == Method::PortIn ? cap::kRead : cap::kWrite))) return Status::BadRights;
    if ((width != 1 && width != 2 && width != 4) || port < k.target->object || port + width - 1 > k.target->extra) return Status::BadArg;
    if (m == Method::PortIn) k.ret(1, arch::port_in(uint16_t(port), unsigned(width)));
    else arch::port_out(uint16_t(port), unsigned(width), uint32_t(k.arg(3)));
    return Status::Ok;
}

Status irq_op(const Call& k, Method m) {
    if (!(k.target->rights & cap::kWrite)) return Status::BadRights;
    if (k.target->type == Type::IrqControl) {
        if (m == Method::GetMsi) {
            uint64_t addr = 0;
            uint32_t data = 0;
            CapSlot* to = k.at(k.arg(1));
            const Status r = to ? irq::get_msi(k.target, to, addr, data) : Status::BadArg;
            if (r == Status::Ok) { k.ret(1, addr); k.ret(2, data); }
            return r;
        }
        CapSlot* dst = k.at(k.arg(2));
        if (m != Method::IrqGet) return Status::BadOp;
        return dst ? irq::get(k.target, k.arg(1), dst) : Status::BadArg;
    }
    const auto n = uint32_t(k.target->object);
    if (m == Method::IrqBind) return irq::bind(n, k.at(k.arg(1)), k.arg(2));
    return m == Method::IrqAck ? irq::ack(n) : Status::BadOp;
}

Status invoke(const Call& k) {
    if (!k.target || k.target->type == Type::Null) return Status::BadCap;
    auto m = Method(arch::ctx_mr(k.c, 0) >> 32);
    switch (k.target->type) {
    case Type::Untyped: return untyped(k, m);
    case Type::CNode: return cnode(k, m);
    case Type::Thread: return thread_op(k, m);
    case Type::AddressSpace: return address_space(k, m);
    case Type::Frame:
        if (m == Method::GetPhys) { k.ret(1, k.target->object); return Status::Ok; }
        if (m != Method::SyncCode) return Status::BadOp;
        if (!(k.target->rights & cap::kWrite)) return Status::BadRights;
        if (k.target->flags & cap::kFlagDevice) return Status::BadArg;
        arch::sync_icache(mm::p2v(k.target->object), 1ull << k.target->size_bits);
        return Status::Ok;
    case Type::IoPort: return io_port(k, m);
    case Type::Power:
        if (m != Method::Reboot) return Status::BadOp;
        klog::finish();
        return Status::BadOp; // 這台機器沒辦法自己重開
    case Type::IrqControl:
    case Type::IrqHandler: return irq_op(k, m);
    default: return Status::BadOp;
    }
}
} // namespace

void syscall(arch::Context& c) {
    Thread* self = sched::current();
    const uint64_t d = arch::ctx_d(c);
    Status r = Status::BadOp;
    switch (Op(d & 0xFF)) {
    case Op::Call:
    case Op::ReplyRecv:
    case Op::Send:
    case Op::Recv:
    case Op::TrySend:
    case Op::TryRecv:
    case Op::Reply:
    case Op::SaveReply: {
        CapSlot* s = cap::slot(&self->cspace, d >> 32);
        if (Op(d & 0xFF) == Op::Call && !(s && s->type == Type::Endpoint)) { r = invoke({c, self, s}); break; }
        // 先幫忙清正在銷毀的東西：之後轉送權能就不會遇到 Again，訊息不會送到一半
        if (cap::busy() || g_root.current != self) { r = Status::Again; break; }
        r = ipc::slow(self, Op(d & 0xFF), uint32_t(d >> 32));
        // 等到了訊息的人，D 已經由對方寫好；還在等的人，等到時再寫
        if (r == Status::Ok && Op(d & 0xFF) != Op::Send && Op(d & 0xFF) != Op::TrySend && Op(d & 0xFF) != Op::Reply && Op(d & 0xFF) != Op::SaveReply) return;
        break;
    }
    case Op::DebugGetc: {
        int ch = arch::early_console_getc();
        arch::ctx_mr(c, 1) = uint64_t(int64_t(ch));
        r = Status::Ok;
        break;
    }
    case Op::DebugIpc: g_root.no_fast_ipc = (g_root.no_fast_ipc & ~1u) | uint32_t(arch::ctx_mr(c, 1) & 1); r = Status::Ok; break;
    case Op::Yield: sched::yield(); r = Status::Ok; break;
    case Op::DebugPutc: { // 開發版才有；一次最多 8 個字，MR1 的低位元組先印
        uint64_t v = arch::ctx_mr(c, 1);
        if (uint32_t(arch::ctx_mr(c, 0) >> 32) == abi::kLabelLine) { // 先存著，滿一行才一次印完：低優先權的服務一行才不會被插隊切成兩半
            Thread& t = *sched::current();
            for (int i = 0; i < 8 && (v & 0xFF); ++i, v >>= 8) {
                if (t.line_len < sizeof t.line - 1) t.line[t.line_len++] = char(v);
                if (char(v) != '\n' && t.line_len < sizeof t.line - 1) continue;
                t.line[t.line_len] = 0;
                t.line_len = 0;
                klog::puts(t.line);
            }
            r = Status::Ok;
            break;
        }
        for (int i = 0; i < 8 && (v & 0xFF); ++i, v >>= 8) klog::putc(char(v));
        if (!v) klog::flush(); // 空的：只是請核心把還沒印的印完
        r = Status::Ok;
        break;
    }
    default: break;
    }
    arch::ctx_d(c) = uint64_t(r); // badge 是 0；自己剛被銷毀時寫了也沒關係，這份暫存器不會再用
}

} // namespace zeton
