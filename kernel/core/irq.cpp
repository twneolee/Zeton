// Zeton — 裝置中斷 → Notification（說明見 zeton/irq.h）
#include <zeton/arch.h>
#include <zeton/ipc.h>
#include <zeton/irq.h>
#include <zeton/root.h>

namespace zeton::irq {
using cap::Status, abi::Type;

namespace {
bool taken(uint32_t n) { return n < kMax && g_root.irq_taken[n / 32] >> (n & 31) & 1; }
} // namespace

static Status take(cap::CapSlot* control, uint64_t n, cap::CapSlot* dst) {
    if (cap::busy()) return Status::Again; // 正在清的東西裡可能就有這條線
    if (taken(uint32_t(n))) return Status::SlotBusy;
    Status s = cap::add_child(control, dst, Type::IrqHandler, n);
    if (s != Status::Ok) return s;
    arch::irq_mask(uint32_t(n));
    g_root.irq_taken[n / 32] |= 1u << (n & 31);
    return Status::Ok;
}
Status get(cap::CapSlot* control, uint64_t n, cap::CapSlot* dst) {
    return n < kMax && arch::irq_usable(uint32_t(n)) ? take(control, n, dst) : Status::BadArg;
}
Status get_msi(cap::CapSlot* control, cap::CapSlot* dst, uint64_t& addr, uint32_t& data) {
    if (cap::busy()) return Status::Again; // 正在清的東西裡可能有空出來的
    bool any = false;
    for (uint32_t n = 0; n < kMax; ++n) {
        if (!arch::msi_message(n, addr, data)) continue;
        any = true;
        if (!taken(n)) return take(control, n, dst);
    }
    return any ? Status::NoMemory : Status::BadOp;
}

Status bind(uint32_t n, cap::CapSlot* src, uint64_t bits) {
    if (cap::busy()) return Status::Again;
    if (!src || src->type != Type::Notification) return Status::BadCap;
    if (!(src->rights & cap::kWrite)) return Status::BadRights;
    if (src->badge) bits = src->badge;
    if (!bits) return Status::BadArg;
    cap::CapSlot* e = &g_root.irq_table[n];
    cap::drop(e);
    Status s = cap::copy(e, src);
    if (s == Status::Ok) e->extra = bits;
    return s;
}

Status ack(uint32_t n) {
    if (g_root.irq_table[n].type != Type::Notification) return Status::BadArg; // 沒有人會收到：不放開
    arch::irq_unmask(n);
    return Status::Ok;
}

bool fired(uint32_t n) {
    if (!taken(n)) return false;
    arch::irq_mask(n);
    const cap::CapSlot& e = g_root.irq_table[n];
    if (e.type == Type::Notification) ipc::signal(reinterpret_cast<ipc::Notification*>(e.object), e.extra);
    return true;
}

void released(uint32_t n) {
    g_root.irq_taken[n / 32] &= ~(1u << (n & 31));
    cap::drop(&g_root.irq_table[n]);
    if (n && n == g_root.console_irq) arch::irq_unmask(n);
    else arch::irq_mask(n);
}

} // namespace zeton::irq
