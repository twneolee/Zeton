// Zeton — 權能的操作（說明見 zeton/cap.h）
#include <zeton/cap.h>
#include <zeton/mm.h>
#include <zeton/objects.h>
#include <zeton/root.h>

namespace zeton::cap {

namespace {

// 平常深度就是第幾代。故意一直撤銷到一半可以讓它慢慢變大；到這裡就不准再往下衍生，絕不能繞回 0
constexpr uint32_t kMaxDepth = 1u << 31;

bool same_object(const CapSlot* a, const CapSlot* b) {
    return b && a->type == b->type && a->object == b->object && a->size_bits == b->size_bits;
}
// 指著同一個物件的權能在串列上一定連在一起（複製出來的插在來源正後面；Untyped 不能複製），所以看左右就知道
bool is_last(const CapSlot* s) { return !same_object(s, s->prev) && !same_object(s, s->next); }

void clear(CapSlot* s) { // dying_* 不動
    s->object = 0;
    s->type = Type::Null;
    s->rights = s->size_bits = s->flags = 0;
    s->badge = 0;
    s->extra = 0;
    s->aspace = s->depth = 0;
    s->prev = s->next = nullptr;
}

// 同一個父親的孩子，深度由前到後只會一樣或變小；不然後面的會變成前面的後代。平常孩子就是父親 + 1，
// 但撤銷做到一半時可能更深（見 remove），所以新的插在最前面時要至少和原來的第一個一樣深
void insert_child(CapSlot* parent, CapSlot* s) {
    s->depth = has_children(parent) ? parent->next->depth : parent->depth + 1;
    s->prev = parent;
    s->next = parent->next;
    if (s->next) s->next->prev = s;
    parent->next = s;
}

void zero(uint64_t pa, uint64_t bytes) {
    auto* p = static_cast<uint64_t*>(mm::p2v(pa));
    for (uint64_t i = 0; i < bytes / 8; ++i) p[i] = 0;
}

// 物件的最後一個權能沒了
void destroy(const CapSlot& c) {
    switch (c.type) {
    case Type::CNode: { // 裡面可能還有很多權能，甚至又是別的 CNode 的最後一個：不遞迴，排進佇列慢慢清
        auto* first = reinterpret_cast<CapSlot*>(c.object);
        first->dying_pos = 1ull << (c.size_bits + 32);
        first->dying_next = g_root.dying;
        g_root.dying = first;
        break;
    }
    default: objects::destroyed(c);
    }
}

// 後代改掛到上一層：深度往上移，要走過所有後代。revoke 刪的是緊接在父親後面的那格，後代本來就全部要刪，
// 位置也已經緊接父親，不移也還是父親的後代，所以它可以不付這個代價（keep_depth）
void remove(CapSlot* s, bool keep_depth = false) {
    if (!keep_depth) {
        uint32_t d = s->depth, top = ~0u; // top：目前這棵子樹的頂端原本的深度
        for (CapSlot* n = s->next; n && n->depth > d; n = n->next) {
            if (n->depth < top) top = n->depth;
            n->depth -= top - d;
        }
    }
    CapSlot old = *s;
    bool last = is_last(s);
    if (s->prev) s->prev->next = s->next;
    if (s->next) s->next->prev = s->prev;
    clear(s);
    objects::removed(old); // 對映要先拿掉，記憶體才能重用
    if (last) destroy(old);
}

// 清正在銷毀的 CNode，直到清完或工作量用完。在清完以前，它們的記憶體雖然已經沒有權能指著，但還不能重用，
// 所以每個會改權能的操作都先做這件事，沒清完就回 Again
bool reap(unsigned& budget) {
    while (CapSlot* n = g_root.dying) {
        uint32_t i = uint32_t(n->dying_pos), count = uint32_t(n->dying_pos >> 32), looked = 0;
        for (; i < count && looked < 16; ++looked) { // 看 16 個空格算一份工作
            CapSlot* s = n + i++;
            if (s->type == Type::Null) continue;
            n->dying_pos = uint64_t(count) << 32 | i;
            remove(s); // 可能把另一個 CNode 排到最前面
            break;
        }
        n->dying_pos = uint64_t(count) << 32 | i;
        if (i == count && g_root.dying == n) {
            g_root.dying = n->dying_next;
            n->dying_next = nullptr;
            n->dying_pos = 0;
        }
        if (!--budget) break;
    }
    return !g_root.dying;
}

Status derive(CapSlot* dst, CapSlot* src, uint8_t rights, uint32_t badge, unsigned budget) {
    if (!budget || !reap(budget)) return Status::Again;
    if (!src || !dst || src->type == Type::Null) return Status::BadCap;
    // Untyped 有兩份的話，兩邊會切出重疊的物件；PageTable 只能裝在一個地方；Reply 只能用一次；IrqControl 只有一個
    if (src->type == Type::Untyped || src->type == Type::PageTable || src->type == Type::Reply || src->type == Type::IrqControl || src->type == Type::Power) return Status::BadOp;
    const uint32_t lo = badge & 0xFFFF, hi = badge >> 16;
    const bool ports = src->type == Type::IoPort && badge; // 縮小範圍，不是 badge
    if (ports && (lo > hi || lo < src->object || hi > src->extra)) return Status::BadArg;
    if (badge && !ports && (src->badge || (src->type != Type::Endpoint && src->type != Type::Notification))) return Status::BadArg;
    if (dst->type != Type::Null) return Status::SlotBusy;
    if (src->depth >= kMaxDepth) return Status::NoMemory;
    dst->object = src->object;
    dst->type = src->type;
    dst->rights = src->rights & rights;
    dst->size_bits = src->size_bits;
    dst->flags = src->flags;
    dst->badge = badge && !ports ? badge : src->badge;
    dst->extra = src->type == Type::Frame ? 0 : src->extra; // 新的 Frame 權能還沒有對映
    if (ports) { dst->object = lo; dst->extra = hi; }
    dst->aspace = 0;
    insert_child(src, dst);
    return Status::Ok;
}
} // namespace

unsigned object_bits(Type t, unsigned n) {
    switch (t) {
    case Type::Untyped: return n >= kMinUntypedBits && n <= kMaxUntypedBits ? n : 0;
    case Type::CNode: return n >= 1 && n <= kMaxCNodeBits ? n + 6 : 0;
    case Type::Frame: return n == 12 || n == 21 ? n : 0;
    case Type::Thread: return n ? 0 : 10;
    case Type::AddressSpace:
    case Type::PageTable: return n ? 0 : 12;
    case Type::Endpoint:
    case Type::Notification: return n ? 0 : 6;
    default: return 0; // 其他的不是從記憶體切出來的
    }
}

CapSlot* slot(const CapSlot* c, uint64_t i) {
    if (!c || c->type != Type::CNode || i >> c->size_bits) return nullptr;
    return reinterpret_cast<CapSlot*>(c->object) + i;
}

bool has_children(const CapSlot* s) { return s->next && s->next->depth > s->depth; }

Status retype(CapSlot* ut, Type t, unsigned size_bits, CapSlot* dst, uint64_t start, uint64_t count, unsigned budget) {
    if (!budget || !reap(budget)) return Status::Again;
    if (!ut || ut->type != Type::Untyped || !dst || dst->type != Type::CNode) return Status::BadCap;
    const unsigned bits = object_bits(t, size_bits);
    const bool device = ut->flags & kFlagDevice;
    if (!bits || !count) return Status::BadArg;
    if (device && t != Type::Frame && t != Type::Untyped) return Status::BadArg;
    const uint64_t slots = 1ull << dst->size_bits;
    if (start >= slots || count > slots - start) return Status::BadArg;
    const bool clean = !device && t != Type::Untyped;
    if (count > kMaxZero >> 6 || (clean && count > kMaxZero >> bits)) return Status::BadArg;

    const uint64_t size = 1ull << ut->size_bits, unit = 1ull << bits;
    // 後代都沒了就從頭用起。ut 自己是 2^n 對齊的，所以在裡面對齊就好
    uint64_t used = has_children(ut) ? ut->extra : 0;
    if (bits > ut->size_bits || ut->depth >= kMaxDepth) return Status::NoMemory;
    used = (used + unit - 1) & ~(unit - 1);
    if (used > size || count > (size - used) >> bits) return Status::NoMemory;
    CapSlot* out = slot(dst, start);
    for (uint64_t i = 0; i < count; ++i)
        if (out[i].type != Type::Null) return Status::SlotBusy;

    if (!objects::can_create(t, count)) return Status::NoMemory;
    const uint64_t pa = ut->object + used;
    if (clean) zero(pa, count << bits);
    const bool phys = t == Type::Untyped || t == Type::Frame;
    for (uint64_t i = count; i--;) { // 倒著插，串列上的順序就和格子一樣
        CapSlot* s = out + i;
        uint64_t at = pa + (i << bits);
        s->object = phys ? at : reinterpret_cast<uint64_t>(mm::p2v(at));
        s->type = t;
        s->rights = kAllRights;
        s->size_bits = uint8_t(size_bits);
        s->flags = ut->flags & kFlagDevice;
        insert_child(ut, s);
        objects::created(s);
    }
    ut->extra = used + (count << bits);
    return Status::Ok;
}

Status copy(CapSlot* dst, CapSlot* src, unsigned budget) { return derive(dst, src, kAllRights, 0, budget); }
Status mint(CapSlot* dst, CapSlot* src, uint8_t rights, uint32_t badge, unsigned budget) { return derive(dst, src, rights, badge, budget); }

Status add_child(CapSlot* parent, CapSlot* dst, Type t, uint64_t object, unsigned budget) {
    if (!budget || !reap(budget)) return Status::Again;
    if (dst->type != Type::Null) return Status::SlotBusy;
    if (parent->depth >= kMaxDepth) return Status::NoMemory;
    dst->object = object;
    dst->type = t;
    dst->rights = kAllRights;
    insert_child(parent, dst);
    return Status::Ok;
}

Status move(CapSlot* dst, CapSlot* src, unsigned budget) {
    if (!budget || !reap(budget)) return Status::Again;
    if (!src || !dst || src->type == Type::Null) return Status::BadCap;
    if (dst->type != Type::Null) return Status::SlotBusy;
    *dst = *src; // reap 清完了，兩邊的 dying_* 都是 0
    if (dst->prev) dst->prev->next = dst;
    if (dst->next) dst->next->prev = dst;
    clear(src);
    objects::moved(dst);
    return Status::Ok;
}

Status del(CapSlot* s, unsigned budget) {
    if (!budget || !reap(budget)) return Status::Again;
    if (!s) return Status::BadCap;
    if (s->type == Type::Null) return Status::Ok; // 上次回 Again 之後再呼叫就會到這裡
    remove(s);
    --budget;
    return !g_root.dying || (budget && reap(budget)) ? Status::Ok : Status::Again;
}

Status revoke(CapSlot* s, unsigned budget) {
    if (!budget || !reap(budget)) return Status::Again;
    if (!s || s->type == Type::Null) return Status::BadCap;
    while (budget) {
        // 先把連帶的清完再刪下一格。清的時候可能刪到 s 自己（s 放在從它切出來的 CNode 裡）
        if (!reap(budget) || !budget) return Status::Again;
        if (s->type == Type::Null) return Status::Aborted;
        if (!has_children(s)) return Status::Ok;
        remove(s->next, true);
        --budget;
    }
    return Status::Again;
}

bool busy(unsigned budget) { return !reap(budget); }

void drop(CapSlot* s) { if (s->type != Type::Null) remove(s); }

void put_root(CapSlot* s, Type t, uint64_t object, unsigned size_bits, uint8_t flags) {
    clear(s);
    s->object = object;
    s->type = t;
    s->rights = kAllRights;
    s->size_bits = uint8_t(size_bits);
    s->flags = flags;
}

} // namespace zeton::cap
