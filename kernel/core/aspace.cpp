// Zeton — 使用者的位址空間（說明見 zeton/aspace.h）
#include <zeton/arch.h>
#include <zeton/aspace.h>
#include <zeton/mm.h>
#include <zeton/paging.h>
#include <zeton/root.h>

namespace zeton::aspace {

namespace {
using abi::Type;
constexpr uint64_t span(int level) { return kPageSize << (9 * level); }

uint32_t ref_of(const CapSlot& as) { return uint32_t(as.extra); }
const Entry* entry(uint32_t ref) { // 編號還是同一代才算
    const Entry& e = g_root.aspaces[ref & kIdMask];
    return ref && e.root && e.gen == ref >> 10 ? &e : nullptr;
}
bool is_active(uint32_t ref) { return g_root.active_aspace == ref; }

Pte* table(uint64_t pa) { return static_cast<Pte*>(mm::p2v(pa)); }

// 走到 level 那一層的項目；中途缺頁表時停在缺的那層，at 是實際停在哪層
Pte* walk(uint64_t root, uint64_t va, int level, int& at) {
    Pte* t = table(root);
    for (at = arch::kLevels - 1;; --at) {
        Pte* e = &t[table_index(va, at)];
        if (at == level || !arch::pte_present(*e) || arch::pte_is_leaf(*e, at)) return e;
        t = table(arch::pte_pa(*e));
    }
}

void unmap_frame(const CapSlot& f) {
    const Entry* as = entry(f.aspace);
    if (!as) return;
    int want = f.size_bits == 21, at;
    Pte* e = walk(as->root, f.extra, want, at);
    // 中間的頁表可能先被拿掉、換成別的：要真的還指著這一頁才清
    if (at != want || !arch::pte_present(*e) || !arch::pte_is_leaf(*e, at) || arch::pte_pa(*e) != f.object) return;
    *e = 0;
    arch::tlb_flush_page(f.aspace & kIdMask, f.extra, is_active(f.aspace));
}

void unmap_table(const CapSlot& t) {
    uint64_t pa = mm::v2p(reinterpret_cast<void*>(t.object));
    int want = int(t.extra & 0xFFF), at;
    if (const Entry* as = entry(t.aspace)) {
        Pte* e = walk(as->root, t.extra & ~0xFFFull, want, at);
        if (at == want && arch::pte_present(*e) && !arch::pte_is_leaf(*e, at) && arch::pte_pa(*e) == pa) {
            *e = 0;
            arch::tlb_flush_aspace(t.aspace & kIdMask, is_active(t.aspace)); // 底下可能有很多頁
        }
    }
}
} // namespace

bool can_create(uint64_t count) {
    for (uint32_t i = 1; i < kIds && count; ++i)
        if (!g_root.aspaces[i].root) --count;
    return !count;
}

void create(CapSlot* s) {
    auto* root = reinterpret_cast<Pte*>(s->object);
    if (arch::kSharedRoot) { // 核心半部的頂層項目開機後就不再增減，抄一份就好
        const Pte* k = table(g_root.page_root);
        for (int i = 256; i < 512; ++i) root[i] = k[i];
    }
    for (uint32_t i = 1; i < kIds; ++i) {
        Entry& e = g_root.aspaces[i];
        if (e.root) continue;
        e.root = mm::v2p(root);
        e.gen = (e.gen + 1) & 0x3FFFFF;
        s->extra = i | e.gen << 10;
        arch::tlb_flush_aspace(i, false); // 這個編號上一位主人留下的
        return;
    }
}

void destroy(const CapSlot& c) {
    uint32_t ref = ref_of(c);
    if (is_active(ref)) activate(nullptr); // 頁表馬上要被重用，CPU 不能還在用它
    if (Entry& e = g_root.aspaces[ref & kIdMask]; e.root && e.gen == ref >> 10) e.root = 0;
}

void removed(const CapSlot& c) {
    if (!c.aspace) return;
    if (c.type == Type::Frame) unmap_frame(c);
    else if (c.type == Type::PageTable) unmap_table(c);
}

Status map_table(CapSlot* as, CapSlot* t, uint64_t va, uint64_t& level) {
    if (!as || as->type != Type::AddressSpace || !t || t->type != Type::PageTable) return Status::BadCap;
    if (va >= abi::kUserTop) return Status::BadArg;
    if (t->aspace) return Status::SlotBusy; // 已經裝在別的地方
    const Entry* a = entry(ref_of(*as));
    if (!a) return Status::BadCap;
    int at;
    Pte* e = walk(a->root, va, 0, at);
    if (at == 0 || arch::pte_present(*e)) return Status::SlotBusy; // 每一層都有了，或已經是 2 MB 頁
    *e = arch::make_table(mm::v2p(reinterpret_cast<void*>(t->object)));
    arch::tlb_sync_new();
    t->aspace = ref_of(*as);
    t->extra = (va & ~(span(at) - 1)) | uint64_t(at);
    level = uint64_t(at);
    return Status::Ok;
}

Status map_frame(CapSlot* as, CapSlot* f, uint64_t va, uint8_t rights, abi::MapKind kind, uint64_t& level) {
    if (!as || as->type != Type::AddressSpace || !f || f->type != Type::Frame) return Status::BadCap;
    const uint64_t size = 1ull << f->size_bits;
    if ((va & (size - 1)) || va < abi::kUserBase || va >= abi::kUserTop || size > abi::kUserTop - va) return Status::BadArg;
    if (!(rights & cap::kRead) || (rights & ~7) || ((rights & cap::kWrite) && (rights & cap::kExec))) return Status::BadArg;
    if (rights & ~f->rights) return Status::BadRights;
    const bool device = f->flags & cap::kFlagDevice;
    if (kind != abi::MapKind::Default && (kind != abi::MapKind::WriteCombine || !device)) return Status::BadArg; // RAM 只能用一種快取方式對映
    if (device && (rights & cap::kExec)) return Status::BadArg;
    const uint32_t ref = ref_of(*as);
    const Entry* a = entry(ref);
    if (!a) return Status::BadCap;
    const bool again = entry(f->aspace) != nullptr; // 已經對映：只准原地改權限
    if (again && (f->aspace != ref || f->extra != va)) return Status::SlotBusy;
    int want = f->size_bits == 21, at;
    Pte* e = walk(a->root, va, want, at);
    if (at != want) {
        if (arch::pte_present(*e)) return Status::SlotBusy; // 在一個 2 MB 頁裡面
        level = uint64_t(at);
        return Status::NoTable;
    }
    const bool present = arch::pte_present(*e);
    if (present && (!again || !arch::pte_is_leaf(*e, at) || arch::pte_pa(*e) != f->object)) return Status::SlotBusy;
    Prot p{bool(rights & cap::kWrite), bool(rights & cap::kExec), true,
           !device ? MemKind::Normal : kind == abi::MapKind::WriteCombine ? MemKind::WriteCombine : MemKind::Device};
    if (p.x) arch::sync_icache(mm::p2v(f->object), size); // 內容是經由別的位址寫的
    *e = arch::make_leaf(f->object, at, p);
    if (present) arch::tlb_flush_page(ref & kIdMask, va, is_active(ref));
    else arch::tlb_sync_new();
    f->aspace = ref;
    f->extra = va;
    return Status::Ok;
}

Status unmap(CapSlot* s) {
    if (!s || (s->type != Type::Frame && s->type != Type::PageTable)) return Status::BadCap;
    if (!s->aspace) return Status::Ok;
    removed(*s);
    if (s->type == Type::PageTable) { // 再裝到別的地方時，不能帶著舊的項目
        auto* t = reinterpret_cast<Pte*>(s->object);
        for (int i = 0; i < 512; ++i) t[i] = 0;
    }
    s->aspace = 0;
    s->extra = 0;
    return Status::Ok;
}

void activate(const CapSlot* as) {
    const Entry* a = as && as->type == Type::AddressSpace ? entry(ref_of(*as)) : nullptr;
    uint32_t ref = a ? ref_of(*as) : 0;
    if (g_root.active_aspace == ref) return;
    g_root.active_aspace = ref;
    arch::activate_aspace(a ? a->root : 0, ref & kIdMask);
}

uint64_t translate(const CapSlot* as, uint64_t va) {
    const Entry* a = entry(ref_of(*as));
    if (!a || va >= abi::kUserTop) return ~0ull;
    int at;
    Pte* e = walk(a->root, va, 0, at);
    if (!arch::pte_present(*e) || !arch::pte_is_leaf(*e, at)) return ~0ull;
    return arch::pte_pa(*e) + (va & (span(at) - 1));
}

} // namespace zeton::aspace
