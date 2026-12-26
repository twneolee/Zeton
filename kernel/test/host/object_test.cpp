// 位址空間、執行緒、排程（core/{aspace,thread,objects}.cpp）的主機端測試：隨機操作，每步檢查不變量
//   object_test [步數] [種子]
// 頁表用 x86_64 的格式（四層）。最重要的一條：頁表裡每一個葉節點，都要有一個還活著的 Frame 權能說它對映在那裡——
// 少清一個，就是有人還摸得到已經被收回的記憶體。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <tuple>
#include <vector>
#include <zeton/arch_pcid.h>
#include <zeton/aspace.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/paging.h>
#include <zeton/root.h>
#include <zeton/trap.h>
#include <zeton/thread.h>

using namespace zeton;
using cap::CapSlot;
using cap::Status;
using abi::Type;

constexpr uint64_t kPhys = 0x40000000, kRam = 32 << 20;
alignas(1 << 21) static uint8_t g_ram[kRam];
namespace zeton { KernelRoot g_root; }
namespace zeton::mm {
void* p2v(uint64_t pa) { return g_ram + (pa - kPhys); }
uint64_t v2p(const void* va) { return kPhys + uint64_t(static_cast<const uint8_t*>(va) - g_ram); }
}
namespace zeton::klog {
void puts(const char*) {}
void hex(uint64_t) {}
void dec(uint64_t) {}
}

static uint64_t g_step = 0, g_seed = 1, g_now = 0, g_alarm = ~0ull, g_active_root = 0;
#define CHECK(c) do { if (!(c)) { printf("失敗 種子 %llu 第 %llu 步：%s（第 %d 行）\n", (unsigned long long)g_seed, (unsigned long long)g_step, #c, __LINE__); std::abort(); } } while (0)

// ---- 假的硬體：TLB 記得它看過的翻譯，沒有清就會留著 ----
struct TlbEntry { uint64_t pa; uint32_t id; };
static std::map<std::pair<uint32_t, uint64_t>, uint64_t> g_tlb; // (編號, 虛擬頁) → 實體頁；和 ARM 一樣，切換時不清
// 同時再模擬一顆有 PCID 的 x86：只有正在用的編號查得到、清得到，其他的靠換過去時清。
// QEMU 的 TCG 沒有 PCID，這條路只有這裡和實機測得到
static std::map<std::pair<uint32_t, uint64_t>, uint64_t> g_tlb86;
static arch::Pcid g_pcid;
static uint64_t g_cr3 = 0, g_kept = 0, g_dropped = 0;
static void drop86(uint32_t id) { std::erase_if(g_tlb86, [&](auto& e) { return e.first.first == id; }); }
arch::Context* zeton::trap::syscall(arch::Context&) { return nullptr; }
extern "C" void zeton_guard_fail() {}
namespace zeton::arch {
uint64_t now() { return g_now; }
void set_alarm(uint64_t d) { g_alarm = d; }
void tlb_sync_new() {}
void sync_icache(const void*, uint64_t) {}
void set_trap_frame(Context*) {}
static bool g_step_mode = false;
void step_mode(bool on) { g_step_mode = on; }
void irq_mask(uint32_t) {}
void irq_unmask(uint32_t) {}
bool msi_message(uint32_t n, uint64_t& a, uint32_t& d) { a = 0xFEE00000; d = n; return n >= 64 && n < 66; }
bool irq_usable(uint32_t) { return true; }
void activate_aspace(uint64_t root, uint32_t id) {
    g_active_root = root;
    uint64_t v = g_pcid.cr3(root, id);
    ++(v & Pcid::kKeep ? g_kept : g_dropped);
    if (!(v & Pcid::kKeep)) drop86(v & 0xFFF);
    g_cr3 = v & ~Pcid::kKeep;
}
void tlb_flush_page(uint32_t id, uint64_t va, bool active) {
    g_tlb.erase({id, va});
    CHECK(active == ((g_cr3 & 0xFFF) == id));
    if (active) g_tlb86.erase({id, va}); else g_pcid.defer(id);
}
void tlb_flush_aspace(uint32_t id, bool active) {
    std::erase_if(g_tlb, [&](auto& e) { return e.first.first == id; });
    if (active) drop86(id); else g_pcid.defer(id);
}
}

static std::mt19937_64 rng;
static uint64_t rnd(uint64_t n) { return rng() % n; }
static CapSlot* g_top;
constexpr int kSlots = 256;
static CapSlot* at(uint64_t i) { return cap::slot(g_top, i); }
static CapSlot* any(Type t) {
    std::vector<CapSlot*> v;
    for (int i = 8; i < kSlots; ++i) if (at(i)->type == t) v.push_back(at(i));
    return v.empty() ? at(8 + rnd(kSlots - 8)) : v[rnd(v.size())];
}
static CapSlot* unmapped(Type t) { // 多半挑還沒對映的，成功的才夠多
    CapSlot* s = nullptr;
    for (int i = 0; i < 6; ++i) if (s = any(t); !s->aspace) break;
    return s;
}
static uint64_t va() { // 集中在幾個地方，才會撞在一起
    static const uint64_t bases[] = {0x10000, 0x200000, 0x400000, 0x40000000, 0x3FFFE00000};
    uint64_t v = bases[rnd(5)] + rnd(4) * 0x1000;
    if (!rnd(10)) v = rnd(2) ? rng() : abi::kUserTop - 0x1000 * rnd(3);
    if (!rnd(15)) v += 8;
    return v;
}

static uint64_t g_done[12];
static Thread* thread_of(CapSlot* s) { return reinterpret_cast<Thread*>(s->object); }

// ---- 檢查 ----
static void scan(uint64_t pa, int level, uint64_t base, std::map<uint64_t, std::pair<uint64_t, int>>& leaves, std::set<uint64_t>& tables) {
    auto* t = static_cast<Pte*>(mm::p2v(pa));
    for (int i = 0; i < (level == arch::kLevels - 1 ? 256 : 512); ++i) {
        if (!arch::pte_present(t[i])) continue;
        uint64_t v = base + (uint64_t(i) << (12 + 9 * level)), p = arch::pte_pa(t[i]);
        if (arch::pte_is_leaf(t[i], level)) {
            CHECK(!(arch::pte_writable(t[i]) && arch::pte_executable(t[i])));
            leaves[v] = {p, level};
        } else {
            CHECK(tables.insert(p).second); // 一張頁表只裝在一個地方
            scan(p, level - 1, v, leaves, tables);
        }
    }
}
static void check_all() {
    std::map<uint64_t, uint32_t> roots;
    std::set<uint64_t> table_caps;
    // Frame 權能說自己對映在（位址空間、虛擬位址）。可能不只一個：中間的頁表被拿掉後，舊的權能還記著原來的地方
    std::set<std::tuple<uint32_t, uint64_t, uint64_t>> frames;
    auto each = [&](CapSlot* s) {
        if (s->type == Type::AddressSpace) roots[mm::v2p(reinterpret_cast<void*>(s->object))] = uint32_t(s->extra);
        if (s->type == Type::PageTable && s->aspace) table_caps.insert(mm::v2p(reinterpret_cast<void*>(s->object)));
        if (s->type == Type::Frame && s->aspace) frames.insert({s->aspace, s->extra, s->object});
    };
    std::set<Thread*> threads;
    for (int i = 0; i < kSlots; ++i) {
        each(at(i));
        if (at(i)->type == Type::Thread) threads.insert(thread_of(at(i)));
    }
    for (Thread* t : threads) each(&t->vspace);
    int live = 0;
    for (uint32_t i = 0; i < aspace::kIds; ++i) live += g_root.aspaces[i].root != 0;
    CHECK(live == int(roots.size()));
    std::set<uint64_t> tables;
    for (auto [root, ref] : roots) {
        CHECK(g_root.aspaces[ref & 1023].root == root && g_root.aspaces[ref & 1023].gen == ref >> 10);
        std::map<uint64_t, std::pair<uint64_t, int>> leaves;
        scan(root, arch::kLevels - 1, 0, leaves, tables);
        for (auto [v, l] : leaves) {
            CHECK(frames.count({ref, v, l.first})); // 葉節點一定有活著的權能
            g_tlb[{ref & 1023, v}] = l.first;                  // CPU 可能已經看過它
        }
        for (auto& [k, pa] : g_tlb) if (k.first == (ref & 1023)) { auto l = leaves.find(k.second); CHECK(l != leaves.end() && l->second.first == pa); } // 舊的翻譯都清掉了
        if ((g_cr3 & 0xFFF) == (ref & 1023)) { // x86 只看得到正在用的那個
            for (auto& [k, pa] : g_tlb86) if (k.first == (ref & 1023)) { auto l = leaves.find(k.second); CHECK(l != leaves.end() && l->second.first == pa); }
            for (auto [v, l] : leaves) g_tlb86[{ref & 1023, v}] = l.first;
        }
    }
    for (uint64_t t : tables) CHECK(table_caps.count(t));
    std::erase_if(g_tlb, [&](auto& e) { return !g_root.aspaces[e.first.first].root; });

    // 排程
    Thread* cur = g_root.current;
    CHECK(cur && cur->state == ThreadState::Running);
    CHECK(sched::is_idle(cur) || threads.count(cur));
    std::set<Thread*> queued;
    int top = -1;
    for (int p = 0; p < 64; ++p) {
        Queue& q = g_root.ready[p];
        CHECK(!q.head == !q.tail && bool(q.head) == bool(g_root.ready_bits >> p & 1));
        Thread* prev = nullptr;
        for (Thread* t = q.head; t; prev = t, t = t->next) {
            CHECK(t->prev == prev && t->prio == p && t->state == ThreadState::Ready && queued.insert(t).second);
            CHECK(sched::is_idle(t) || threads.count(t));
            top = p;
        }
        CHECK(q.tail == prev);
    }
    for (Thread* t : threads) CHECK((t->state == ThreadState::Ready) == bool(queued.count(t)) && (t->state != ThreadState::Running || t == cur));
    uint32_t steps = 0;
    for (Thread* t : threads) steps += t->step;
    CHECK(steps == g_root.steps && bool(steps) == bool(g_root.no_fast_ipc & 2) && arch::g_step_mode == (steps && cur->step)); // 單步只在那一條跑的時候開
    CHECK(top <= cur->prio);                               // 跑的一定是最優先的
    if (!sched::is_idle(cur) && top == cur->prio) CHECK(g_alarm <= g_root.slice_end); // 有同級在等，一定有鬧鐘
    CHECK(g_active_root == (sched::is_idle(cur) ? 0 : mm::v2p(reinterpret_cast<void*>(cur->vspace.object))) || (sched::is_idle(cur) && !g_root.active_aspace));
}

static std::map<Thread*, uint64_t> g_mark; // 每條執行緒放一個記號在暫存器裡：換來換去要跟著它
static void leave() {
    Thread* before = g_root.current;
    sched::leave();
    const arch::Context& c = g_root.current->ctx;
    if (g_root.current != before) ++g_done[10];
    if (!sched::is_idle(g_root.current)) CHECK(c.rbx == g_mark[g_root.current] && arch::ctx_is_user(c));
    else CHECK(c.rbx == 0xC0DE); // idle
}

// 舊的對映紀錄不能害到後來的人
static void directed() {
    auto make = [](Type t, unsigned bits, uint64_t i) { CHECK(cap::retype(at(4), t, bits, g_top, i, 1) == Status::Ok); return at(i); };
    uint64_t n = 100, l;
    auto map = [&](CapSlot* as, CapSlot* f, uint64_t v) {
        Status s;
        while ((s = aspace::map_frame(as, f, v, 3, abi::MapKind::Default, l)) == Status::NoTable) CHECK(aspace::map_table(as, make(Type::PageTable, 0, n++), v, l) == Status::Ok);
        return s;
    };
    CapSlot *as = make(Type::AddressSpace, 0, 20), *f1 = make(Type::Frame, 12, 21), *f2 = make(Type::Frame, 12, 22);
    CHECK(map(as, f1, 0x400000) == Status::Ok);
    CapSlot* leaf_table = at(n - 1);
    CHECK(aspace::unmap(leaf_table) == Status::Ok && aspace::translate(as, 0x400000) == ~0ull);
    CHECK(map(as, f2, 0x400000) == Status::Ok);
    CHECK(cap::del(f1) == Status::Ok && aspace::translate(as, 0x400000) == f2->object); // f1 記著同一個地方，但那裡已經是 f2
    CHECK(cap::del(as) == Status::Ok);
    CapSlot* as2 = make(Type::AddressSpace, 0, 20); // 拿到同一個編號
    CHECK((as2->extra & 1023) == (f2->aspace & 1023) && as2->extra != f2->aspace);
    CapSlot* f3 = make(Type::Frame, 12, 21);
    CHECK(map(as2, f3, 0x400000) == Status::Ok && map(as2, f2, 0x401000) == Status::Ok); // f2 原來的位址空間沒了，可以再用
    CHECK(cap::revoke(at(4)) == Status::Ok);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    uint64_t steps = argc > 1 ? strtoull(argv[1], nullptr, 0) : 200000;
    g_seed = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1;
    rng.seed(g_seed);
    static CapSlot top;
    cap::put_root(&top, Type::CNode, reinterpret_cast<uint64_t>(g_ram + 0x10000), 8);
    g_top = &top;
    g_root.page_root = kPhys + 0x1000; // 核心頁表：上半部放點東西，看有沒有抄過去
    for (int i = 256; i < 512; ++i) static_cast<Pte*>(mm::p2v(g_root.page_root))[i] = arch::make_table(uint64_t(i) << 12);
    cap::put_root(at(1), Type::CNode, top.object, 8);
    cap::put_root(at(2), Type::Untyped, kPhys + (1 << 20), 20);
    cap::put_root(at(3), Type::Untyped, kPhys + (2 << 20), 21);
    cap::put_root(at(4), Type::Untyped, kPhys + (16 << 20), 24);
    cap::put_root(at(5), Type::Untyped, kPhys + (4 << 20), 14, cap::kFlagDevice);
    g_root.slice = 100;
    sched::init();
    g_root.current->ctx.rbx = 0xC0DE;
    g_pcid.on = true;

    directed();
    for (g_step = 1; g_step <= steps; ++g_step) {
        g_now += rnd(20);
        CapSlot* free = at(8 + rnd(kSlots - 8));
        uint64_t level = 0;
        switch (rnd(24)) {
        case 0: case 1: case 2: case 3: {
            static const struct { Type t; uint8_t bits; } k[] = {{Type::Thread, 0}, {Type::AddressSpace, 0}, {Type::PageTable, 0}, {Type::PageTable, 0}, {Type::PageTable, 0}, {Type::Frame, 12}, {Type::Frame, 12}, {Type::Frame, 21}};
            auto x = k[rnd(8)];
            CapSlot* ut = at(x.bits == 21 ? 4 : 2 + rnd(4));
            uint64_t slot = 8 + rnd(kSlots - 8);
            if (cap::retype(ut, x.t, x.bits, g_top, slot, 1) != Status::Ok) break;
            ++g_done[0];
            if (x.t == Type::AddressSpace) { auto* r = reinterpret_cast<Pte*>(at(slot)->object); for (int i = 0; i < 512; ++i) CHECK(r[i] == (i < 256 ? 0 : arch::make_table(uint64_t(i) << 12))); }
            break;
        }
        case 4: case 5: case 6: { // 對映；缺表就補
            CapSlot *as = any(Type::AddressSpace), *f = rnd(4) ? unmapped(Type::Frame) : any(Type::Frame);
            uint64_t v = va();
            if (f->size_bits == 21 && rnd(8)) v &= ~0x1FFFFFull;
            uint8_t rights = uint8_t(rnd(6) ? 1 + 2 * rnd(2) : rnd(20));
            CapSlot before = *f;
            Status s = aspace::map_frame(as, f, v, rights, abi::MapKind(rnd(12) == 0), level);
            if (s == Status::Ok) {
                ++g_done[1];
                CHECK(aspace::translate(as, v) == f->object && v >= abi::kUserBase && v < abi::kUserTop && !(v & ((1ull << f->size_bits) - 1)) && (rights & 1) && (rights & 6) != 6);
            } else CHECK(!memcmp(&before, f, sizeof(before))); // 失敗就什麼都沒改
            for (int i = 0; i < 4 && s == Status::NoTable; ++i) {
                uint64_t l2 = 0;
                if (aspace::map_table(as, unmapped(Type::PageTable), v, l2) != Status::Ok) break;
                CHECK(l2 == level);
                ++g_done[2];
                if ((s = aspace::map_frame(as, f, v, rights, abi::MapKind::Default, level)) == Status::Ok) { ++g_done[1]; CHECK(aspace::translate(as, v) == f->object); }
            }
            break;
        }
        case 7: if (aspace::map_table(any(Type::AddressSpace), any(Type::PageTable), va(), level) == Status::Ok) ++g_done[2]; break;
        case 8: if (rnd(2)) break; else { CapSlot* s = any(rnd(2) ? Type::Frame : Type::PageTable); if (aspace::unmap(s) == Status::Ok) { ++g_done[3]; CHECK(!s->aspace); } break; }
        case 9: if (cap::copy(free, any(rnd(2) ? Type::Frame : Type::AddressSpace)) == Status::Ok) ++g_done[4]; break;
        case 10: { CapSlot* s = at(8 + rnd(kSlots - 8)); if (cap::move(free, s) == Status::Ok) ++g_done[4]; break; }
        case 11: case 12: cap::del(any(Type(3 + rnd(4)))); ++g_done[5]; break;
        case 13: if (!rnd(40)) { cap::revoke(at(2 + rnd(4))); ++g_done[6]; } else if (!rnd(10)) cap::revoke(any(Type::AddressSpace)); break;
        case 14: case 15: {
            CapSlot* s = any(Type::Thread);
            if (s->type != Type::Thread) break;
            Thread* t = thread_of(s);
            if (thread::configure(t, at(1), any(Type::AddressSpace), nullptr) != Status::Ok) break;
            if (thread::set_regs(t, 0x400000, 0x500000, 1) != Status::Ok) break;
            t->ctx.rbx = g_mark[t] = rng();
            ++g_done[7];
            break;
        }
        case 16: case 17: case 18: { CapSlot* s = any(Type::Thread); if (s->type == Type::Thread && thread::resume(thread_of(s)) == Status::Ok) { CHECK(thread_of(s)->vspace.type == Type::AddressSpace); ++g_done[8]; } break; }
        case 19: { CapSlot* s = any(Type::Thread); if (s->type == Type::Thread) thread::stop(thread_of(s), rnd(2) ? ThreadState::Inactive : ThreadState::Faulted); break; }
        case 20: { // 改優先權
            CapSlot* s = any(Type::Thread);
            if (s->type != Type::Thread) break;
            Thread* t = thread_of(s);
            bool was = t->state == ThreadState::Ready;
            if (was) thread::stop(t, ThreadState::Inactive);
            t->prio = uint8_t(1 + rnd(4));
            if (was) thread::ready(t);
            break;
        }
        case 21: sched::yield(); ++g_done[9]; break;
        case 22: g_now += 150; break;
        case 23: { // 除錯：亂寫暫存器。寫得進去的，一定還是使用者的現場；失敗就什麼都沒改
            CapSlot* s = any(Type::Thread);
            if (s->type != Type::Thread) break;
            Thread* t = thread_of(s);
            const arch::Context before = t->ctx;
            uint64_t v[6], got[6], group = rnd(5);
            for (auto& x : v) x = rnd(3) ? rng() >> rnd(64) : rng();
            const bool parked = t->state == ThreadState::Inactive || t->state == ThreadState::Faulted;
            const Status r = thread::write_regs(t, group, v);
            if (r != Status::Ok) { CHECK(!memcmp(&before, &t->ctx, sizeof before)); CHECK(!parked || group > 2 || !arch::ctx_is_user(before) || (group == 2 && v[4] >= abi::kUserTop)); }
            else {
                CHECK(parked && arch::ctx_is_user(t->ctx) && t->ctx.rip < abi::kUserTop && t->ctx.cs == before.cs && t->ctx.ss == before.ss && ((t->ctx.rflags ^ before.rflags) & ~0xCD5ull) == 0);
                CHECK(thread::read_regs(t, group, got) == Status::Ok);
                for (int i = 0; i < 6; ++i) CHECK(got[i] == v[i] || (group == 2 && i == 5));
                if (g_mark.count(t)) g_mark[t] = t->ctx.rbx;
            }
            if (thread::set_step(t, rnd(2)) == Status::Ok) CHECK(parked && t->step == !!(t->ctx.rflags & 1 << 8));
            break;
        }
        default: break;
        }
        if (g_now >= g_alarm) { g_alarm = ~0ull; sched::on_timer(); }
        leave();
        check_all();
    }
    static const char* const n[] = {"retype", "對映", "裝頁表", "解除", "複製／移動", "刪除", "撤銷", "設定執行緒", "resume", "yield", "換人"};
    printf("通過 %llu 步（種子 %llu）：", (unsigned long long)steps, (unsigned long long)g_seed);
    for (int i = 0; i < 11; ++i) printf("%s %llu ", n[i], (unsigned long long)g_done[i]);
    printf("PCID 換過去時留著 %llu 次、清掉 %llu 次\n", (unsigned long long)g_kept, (unsigned long long)g_dropped);
}
