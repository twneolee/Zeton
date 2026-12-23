// 權能核心（core/cap.cpp）的主機端測試：隨機操作，每一步都和一份「一看就懂」的模型比對，並檢查設計 §7.2 的不變量
//   cap_test [步數] [種子]
// 模型是真的樹（每個節點有父親和孩子清單），核心是一條串列加深度；兩邊的答案要永遠一樣。
// 記憶體是一塊假的 RAM。物件死掉就塗上 0xDD，核心再去讀寫死掉的物件會馬上露餡。
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <vector>
#include <zeton/cap.h>
#include <zeton/mm.h>
#include <zeton/root.h>

using namespace zeton;
using cap::CapSlot;
using cap::Status;
using cap::Type;

// ---- 假的記憶體：實體位址 kPhys 起 4 MiB ----
constexpr uint64_t kPhys = 0x40000000, kRam = 4 << 20;
alignas(1 << 22) static uint8_t g_ram[kRam];
namespace zeton { KernelRoot g_root; }
// 物件本身在 object_test.cpp 測；這裡只測權能
namespace zeton::objects {
bool can_create(Type, uint64_t) { return true; }
void created(CapSlot*) {}
void removed(const CapSlot&) {}
void destroyed(const CapSlot&) {}
void moved(CapSlot*) {}
}
namespace zeton::mm {
void* p2v(uint64_t pa) { return g_ram + (pa - kPhys); }
uint64_t v2p(const void* va) { return kPhys + uint64_t(static_cast<const uint8_t*>(va) - g_ram); }
}

static uint64_t g_step = 0, g_seed = 1;
static const char* g_op = "";
#define CHECK(c) do { if (!(c)) { printf("失敗 種子 %llu 第 %llu 步（%s）：%s（第 %d 行）\n", (unsigned long long)g_seed, (unsigned long long)g_step, g_op, #c, __LINE__); std::abort(); } } while (0)

// ---- 模型 ----
struct Node {
    CapSlot* at;
    uint64_t object = 0; // 實體位址
    Type type = Type::Null;
    uint8_t rights = 0, bits = 0, flags = 0;
    uint32_t badge = 0;
    Node* parent = nullptr;
    std::vector<Node*> kids; // 和串列的順序相同
    uint64_t used = 0;
};
static std::map<CapSlot*, std::unique_ptr<Node>> g_nodes;
static std::vector<Node*> g_roots;

static uint64_t phys_of(const CapSlot* s) {
    return s->type == Type::Untyped || s->type == Type::Frame ? s->object : mm::v2p(reinterpret_cast<void*>(s->object));
}
static uint64_t bytes_of(const Node* n) { return 1ull << cap::object_bits(n->type, n->bits); }
static bool same(const Node* a, const Node* b) { return a->type == b->type && a->object == b->object && a->bits == b->bits; }
static Node* node(CapSlot* s) { auto i = g_nodes.find(s); return i == g_nodes.end() ? nullptr : i->second.get(); }
static std::vector<Node*>& siblings(Node* n) { return n->parent ? n->parent->kids : g_roots; }

static Node* m_add(CapSlot* at, Node* parent, uint64_t object, Type t, unsigned bits, uint8_t rights, uint32_t badge, uint8_t flags) {
    auto n = std::make_unique<Node>();
    n->at = at; n->object = object; n->type = t; n->bits = uint8_t(bits); n->rights = rights; n->badge = badge; n->flags = flags; n->parent = parent;
    Node* r = n.get();
    CHECK(!g_nodes.count(at));
    g_nodes[at] = std::move(n);
    if (parent) parent->kids.insert(parent->kids.begin(), r); else g_roots.push_back(r);
    return r;
}
static void scribble(uint64_t pa, uint64_t n, uint8_t v) { memset(mm::p2v(pa), v, n); }

static std::vector<std::pair<uint64_t, uint64_t>> g_dead; // 這一步死掉的物件：核心做完才塗
static void m_remove(CapSlot* at) { // 刪一格；孩子留在原地改掛到上一層。最後一個 CNode 權能沒了就連裡面的一起刪
    Node* n = node(at);
    CHECK(n);
    bool last = true;
    for (auto& [s, x] : g_nodes) if (x.get() != n && x->type != Type::Untyped && same(x.get(), n)) last = false;
    auto& sib = siblings(n);
    auto pos = std::find(sib.begin(), sib.end(), n);
    for (Node* k : n->kids) k->parent = n->parent;
    pos = sib.erase(pos);
    sib.insert(pos, n->kids.begin(), n->kids.end());
    uint64_t object = n->object, bytes = bytes_of(n);
    unsigned slots = n->type == Type::CNode ? 1u << n->bits : 0;
    bool dies = last && n->type != Type::Untyped && !(n->flags & cap::kFlagDevice);
    g_nodes.erase(at);
    if (!dies) return;
    for (unsigned i = 0; i < slots; ++i) {
        CapSlot* s = static_cast<CapSlot*>(mm::p2v(object)) + i;
        if (node(s)) m_remove(s);
    }
    g_dead.push_back({object, bytes});
}
static void m_flush() { for (auto [a, n] : g_dead) scribble(a, n, 0xDD); g_dead.clear(); }

// ---- 比對 ----
static uint32_t g_max_caps = 0;
static void walk(Node* n, CapSlot*& prev, std::set<CapSlot*>& seen) { // 前序走訪 = 串列順序
    CapSlot* s = n->at;
    CHECK(s->prev == prev);
    if (prev) CHECK(prev->next == s);
    CHECK(s->type == n->type && phys_of(s) == n->object && s->size_bits == n->bits && s->rights == n->rights && s->badge == n->badge && s->flags == n->flags);
    if (n->parent) {
        CHECK(s->depth > n->parent->at->depth);
        CHECK((s->rights & ~n->parent->at->rights) == 0);                    // 不變量 2：權利不會比祖先多
        if (n->parent->type == Type::Untyped) {                              // 不變量 1：在範圍內、在用量以內
            CHECK(n->object >= n->parent->object && n->object + bytes_of(n) <= n->parent->object + n->parent->at->extra);
            CHECK(n->parent->at->extra <= bytes_of(n->parent));
        } else CHECK(same(n, n->parent));
    }
    seen.insert(s);
    prev = s;
    const Node* before = nullptr;
    for (Node* k : n->kids) {
        if (before) CHECK(k->at->depth <= before->at->depth); // 不然會變成前一個的後代
        before = k;
        walk(k, prev, seen);
    }
}
static void compare(bool deep) {
    CHECK(!g_root.dying);
    std::set<CapSlot*> seen;
    for (Node* r : g_roots) { CapSlot* prev = nullptr; walk(r, prev, seen); CHECK(!prev->next); }
    CHECK(seen.size() == g_nodes.size());
    g_max_caps = std::max(g_max_caps, uint32_t(seen.size()));
    if (!deep) return;
    // 活著的 CNode 裡，模型說是空的格子就要是空的
    std::map<uint64_t, const Node*> objs; // 不變量 1、4：不同的物件不重疊
    std::set<uint64_t> nodes;
    for (auto& [s, n] : g_nodes) {
        if (n->type == Type::CNode && nodes.insert(n->object).second)
            for (unsigned i = 0; i < 1u << n->bits; ++i) { CapSlot* c = static_cast<CapSlot*>(mm::p2v(n->object)) + i; CHECK((c->type != Type::Null) == (node(c) != nullptr)); CHECK(!c->dying_next && !c->dying_pos); }
        if (n->type == Type::Untyped) continue;
        auto [it, fresh] = objs.emplace(n->object, n.get());
        if (!fresh) CHECK(same(it->second, n.get()));
    }
    uint64_t end = 0;
    for (auto& [a, n] : objs) { CHECK(a >= end); end = a + bytes_of(n); }
}

// 從核心的串列重建模型（中途被打斷、穿插別的操作之後用）
static void rebuild() {
    std::vector<CapSlot*> heads;
    for (Node* r : g_roots) heads.push_back(r->at);
    std::map<CapSlot*, bool> was;
    for (auto& [s, n] : g_nodes) was[s] = true;
    g_nodes.clear(); g_roots.clear();
    for (CapSlot* h : heads) {
        std::vector<Node*> up;
        for (CapSlot* s = h; s; s = s->next) {
            while (!up.empty() && up.back()->at->depth >= s->depth) up.pop_back();
            CHECK(s == h || !up.empty());
            Node* p = up.empty() ? nullptr : up.back();
            Node* n = m_add(s, nullptr, phys_of(s), s->type, s->size_bits, s->rights, s->badge, s->flags);
            if (p) { g_roots.pop_back(); n->parent = p; p->kids.push_back(n); }
            up.push_back(n);
        }
    }
}

// ---- 隨機操作 ----
static std::mt19937_64 rng;
static uint64_t rnd(uint64_t n) { return rng() % n; }
static CapSlot* any_cap() {
    if (g_nodes.empty()) return nullptr;
    static std::vector<CapSlot*> v;
    v.clear();
    for (auto& [s, n] : g_nodes) v.push_back(s);
    return v[rnd(v.size())];
}
static CapSlot* any_of(Type t) {
    std::vector<CapSlot*> v;
    for (auto& [s, n] : g_nodes) if (n->type == t) v.push_back(s);
    return v.empty() ? nullptr : v[rnd(v.size())];
}
static CapSlot* any_slot() { // 多半挑空的，成功的操作才夠多
    CapSlot* s = nullptr;
    for (int i = 0; i < 6; ++i) { CapSlot* c = any_of(Type::CNode); s = cap::slot(c, rnd(1ull << c->size_bits)); if (!node(s)) break; }
    return s;
}

template <class F> static Status finish(F&& f, unsigned& calls) { // 用很小的工作量重複呼叫到做完
    for (calls = 1;; ++calls) {
        Status s = f(1 + unsigned(rnd(5)));
        if (s != Status::Again) return s;
        CHECK(calls < 1000000);
    }
}

static uint64_t g_stat[8], g_ok[8], g_again = 0, g_aborted = 0, g_cascade = 0;

static void do_retype() {
    g_op = "retype";
    CapSlot *ut = rnd(30) ? any_of(Type::Untyped) : any_cap(), *cn = rnd(30) ? any_of(Type::CNode) : any_cap();
    static const struct { Type t; unsigned bits; } kinds[] = {
        {Type::Untyped, 6}, {Type::Untyped, 10}, {Type::Untyped, 13}, {Type::Untyped, 15}, {Type::Untyped, 16}, {Type::CNode, 1}, {Type::CNode, 2}, {Type::CNode, 3}, {Type::CNode, 5},
        {Type::Thread, 0}, {Type::AddressSpace, 0}, {Type::PageTable, 0}, {Type::Frame, 12}, {Type::Endpoint, 0}, {Type::Notification, 0},
        {Type::Untyped, 5}, {Type::CNode, 0}, {Type::CNode, 16}, {Type::Frame, 13}, {Type::Thread, 1}, {Type::Reply, 0}, {Type::IrqHandler, 0}, {Type::Null, 0}, {Type::Frame, 21}};
    auto k = kinds[rnd(rnd(8) ? 15 : std::size(kinds))];
    uint64_t slots = cn->type == Type::CNode ? 1ull << cn->size_bits : 8;
    uint64_t start = rnd(slots + (rnd(20) ? 0 : 3)), count = rnd(25) ? 1 + rnd(3) : rnd(3) ? rnd(40) : ~0ull - rnd(3);
    for (int i = 0; i < 8 && cn->type == Type::CNode && start < slots && node(cap::slot(cn, start)); ++i) start = rnd(slots);
    Node before = *node(ut);
    unsigned calls;
    Status st = finish([&](unsigned b) { return cap::retype(ut, k.t, k.bits, cn, start, count, b); }, calls);
    // 模型自己算一次該不該成功
    Status want = Status::Ok;
    unsigned bits = cap::object_bits(k.t, k.bits);
    uint64_t used = node(ut)->kids.empty() ? 0 : node(ut)->used, at = 0;
    if (before.type != Type::Untyped || cn->type != Type::CNode) want = Status::BadCap;
    const bool clean = !(before.flags & 1) && k.t != Type::Untyped;
    if (want != Status::Ok) {}
    else if (!bits || !count || (clean && count > cap::kMaxZero >> bits) || ((before.flags & 1) && k.t != Type::Frame && k.t != Type::Untyped) || start >= slots || count > slots - start) want = Status::BadArg;
    else {
        at = (used + (1ull << bits) - 1) >> bits << bits;
        if (at + (count << bits) > 1ull << before.bits) want = Status::NoMemory;
        else for (uint64_t i = 0; i < count; ++i) if (node(cap::slot(cn, start + i))) want = Status::SlotBusy;
    }
    if (st != want) printf("核心 %d、模型 %d：type %d bits %u count %llu\n", int(st), int(want), int(k.t), k.bits, (unsigned long long)count);
    CHECK(st == want);
    if (st != Status::Ok) return;
    ++g_ok[0];
    uint64_t pa = before.object + at;
    Node* un = node(ut);
    un->used = at + (count << bits);
    for (uint64_t i = count; i--;) m_add(cap::slot(cn, start + i), un, pa + (i << bits), k.t, k.bits, 15, 0, before.flags & 1);
    if (k.t == Type::Untyped || (before.flags & 1)) return;
    auto* p = static_cast<const uint8_t*>(mm::p2v(pa)); // 不變量 3：交出去之前清過零
    for (uint64_t i = 0; i < count << bits; ++i) CHECK(p[i] == 0);
    if (k.t != Type::CNode) scribble(pa, count << bits, 0xAA); // 使用者寫了東西
}
static void do_derive() {
    bool minting = rnd(2);
    g_op = minting ? "mint" : "copy";
    CapSlot *src = rnd(50) ? any_cap() : any_slot(), *dst = any_slot();
    uint8_t rights = uint8_t(rnd(16));
    uint32_t badge = rnd(2) ? uint32_t(1 + rnd(1000)) : 0;
    unsigned calls;
    Status st = finish([&](unsigned b) { return minting ? cap::mint(dst, src, rights, badge, b) : cap::copy(dst, src, b); }, calls);
    if (!minting) rights = 15, badge = 0;
    Node* s = node(src);
    Status want = !s ? Status::BadCap : s->type == Type::Untyped || s->type == Type::PageTable ? Status::BadOp
        : badge && (s->badge || (s->type != Type::Endpoint && s->type != Type::Notification)) ? Status::BadArg : node(dst) ? Status::SlotBusy : Status::Ok;
    CHECK(st == want);
    if (st != Status::Ok) return;
    ++g_ok[1];
    m_add(dst, s, s->object, s->type, s->bits, s->rights & rights, badge ? badge : s->badge, s->flags);
}
static void do_move() {
    g_op = "move";
    CapSlot *src = rnd(4) ? any_cap() : any_of(Type::Untyped), *dst = any_slot();
    if (std::find(g_roots.begin(), g_roots.end(), node(src)) != g_roots.end()) return; // 根留在原地，模型比較簡單
    unsigned calls;
    Status st = finish([&](unsigned b) { return cap::move(dst, src, b); }, calls);
    CHECK(st == (node(dst) ? Status::SlotBusy : Status::Ok));
    if (st != Status::Ok) return;
    ++g_ok[2];
    auto h = g_nodes.extract(src);
    h.key() = dst;
    h.mapped()->at = dst;
    g_nodes.insert(std::move(h));
}
static bool is_root(CapSlot* s) { Node* n = node(s); return n && !n->parent; }
static void do_delete() {
    g_op = "delete";
    CapSlot* s = rnd(20) ? any_cap() : any_slot();
    if (is_root(s)) return;
    bool was = node(s) != nullptr;
    size_t n0 = g_nodes.size();
    unsigned calls;
    CHECK(finish([&](unsigned b) { return cap::del(s, b); }, calls) == Status::Ok);
    if (was) m_remove(s);
    if (n0 - g_nodes.size() > 1) ++g_cascade;
    ++g_ok[3];
}
static void do_revoke() {
    g_op = "revoke";
    CapSlot* s = rnd(2) ? any_of(Type::Untyped) : any_cap(); // Untyped 撤乾淨才有記憶體再切
    if (is_root(s) && rnd(4)) return;
    unsigned calls;
    // 中途自己被刪掉後再呼叫會是 BadCap（那一格空了），和同一次呼叫裡的 Aborted 意思一樣
    Status st = finish([&](unsigned b) { return cap::revoke(s, b); }, calls);
    if (calls > 1) ++g_again;
    bool gone = false;
    while (!(gone = !node(s)) && !node(s)->kids.empty()) m_remove(node(s)->kids.front()->at);
    if (gone) ++g_aborted;
    CHECK(gone ? st == Status::Aborted || st == Status::BadCap : st == Status::Ok);
    ++g_ok[4];
}
// 撤銷做到一半就去做別的事：核心要自己保護好正在銷毀的記憶體。答案和順序有關，所以只檢查不變量，再重建模型
static void do_interleaved() {
    g_op = "interleaved";
    CapSlot* s = any_cap();
    if (is_root(s)) return;
    (void)(rnd(2) ? cap::revoke(s, 1) : cap::del(s, 1));
    for (int i = 0; i < 3; ++i) {
        // 這時模型已經過時，格子要從核心這邊看：從根 CNode 找
        CapSlot* top = g_roots[0]->at;
        CapSlot *a = cap::slot(top, rnd(1ull << top->size_bits)), *b = cap::slot(top, rnd(1ull << top->size_bits));
        CapSlot *ut = g_roots[1 + rnd(g_roots.size() - 1)]->at;
        switch (rnd(4)) {
        case 0: cap::retype(ut, Type::CNode, 3, top, rnd(1ull << top->size_bits), 1, 1); break;
        case 1: cap::copy(a, b, 1); break;
        case 2: if (!is_root(a)) cap::del(a, 1); break;
        case 3: cap::move(a, b, 1); break;
        }
    }
    unsigned calls;
    CapSlot* empty = nullptr;
    finish([&](unsigned b) { return cap::del(empty, b); }, calls); // 空的刪除：只清完剩下的（回 BadCap）
    CHECK(!g_root.dying);
    std::map<uint64_t, uint64_t> old; // 哪些物件死了
    for (auto& [p, n] : g_nodes) if (n->type != Type::Untyped && !(n->flags & 1)) old[n->object] = bytes_of(n.get());
    std::map<CapSlot*, uint64_t> used;
    rebuild();
    for (auto& [p, n] : g_nodes) if (n->type == Type::Untyped) n->used = p->extra;
    std::vector<std::pair<uint64_t, uint64_t>> live;
    for (auto& [p, n] : g_nodes) if (n->type != Type::Untyped) live.push_back({n->object, n->object + bytes_of(n.get())});
    for (auto [a, n] : old) {
        bool dead = true;
        for (auto [x, y] : live) if (x < a + n && a < y) dead = false;
        if (dead) g_dead.push_back({a, n});
    }
    ++g_ok[5];
}

// ---- 固定的情境 ----
static void directed() {
    g_op = "directed";
    CapSlot* top = g_roots[0]->at;
    CapSlot* ut = g_roots[1]->at;
    auto S = [&](uint64_t i) { return cap::slot(top, i); };
    // 刪掉中間那層，後代要歸上一層，不能變成旁邊那個的後代
    CHECK(cap::retype(ut, Type::Endpoint, 0, top, 10, 1) == Status::Ok);
    CHECK(cap::copy(S(11), S(10)) == Status::Ok);  // A
    CHECK(cap::mint(S(12), S(11), 3, 77) == Status::Ok); // A 的孩子
    CHECK(cap::copy(S(13), S(10)) == Status::Ok);  // C，排在 A 前面
    CHECK(S(12)->badge == 77 && S(12)->rights == 3);
    CHECK(cap::del(S(11)) == Status::Ok);
    CHECK(cap::revoke(S(13)) == Status::Ok && S(12)->type == Type::Endpoint);
    CHECK(cap::mint(S(14), S(12), 15, 5) == Status::BadArg && cap::mint(S(14), S(12), 15, 0) == Status::Ok && S(14)->rights == 3 && S(14)->badge == 77);
    CHECK(cap::revoke(S(10)) == Status::Ok && S(12)->type == Type::Null && S(14)->type == Type::Null);
    CHECK(cap::revoke(ut) == Status::Ok && S(10)->type == Type::Null);
    // 撤完就能從頭用起：同一個位址
    CHECK(cap::retype(ut, Type::Frame, 12, top, 10, 1) == Status::Ok && S(10)->object == ut->object);
    CHECK(cap::revoke(ut) == Status::Ok);
    // 自己裝著自己的 CNode、互相裝著對方的兩個 CNode
    CHECK(cap::retype(ut, Type::CNode, 4, top, 10, 2) == Status::Ok);
    CapSlot *a = cap::slot(S(10), 0), *b = cap::slot(S(11), 15);
    CHECK(cap::copy(cap::slot(S(10), 5), S(10)) == Status::Ok);
    CHECK(cap::copy(a, S(11)) == Status::Ok && cap::copy(b, S(10)) == Status::Ok);
    CHECK(cap::revoke(ut) == Status::Ok && !g_root.dying && !cap::has_children(ut));
    // Untyped 的權能放在從它切出來的 CNode 裡，再撤銷它
    CHECK(cap::retype(ut, Type::Untyped, 14, top, 10, 1) == Status::Ok);
    CHECK(cap::retype(S(10), Type::CNode, 2, top, 11, 1) == Status::Ok);
    CapSlot* in = cap::slot(S(11), 1);
    CHECK(cap::move(in, S(10)) == Status::Ok);
    CHECK(cap::revoke(in) == Status::Aborted);
    CHECK(!cap::has_children(ut) && !g_root.dying);
    // 銷毀中不能重用：4 格工作量清不完 32 格的 CNode
    CHECK(cap::retype(ut, Type::CNode, 5, top, 10, 1) == Status::Ok);
    for (int i = 0; i < 32; ++i) CHECK(cap::retype(g_roots[2]->at, Type::Notification, 0, S(10), uint64_t(i), 1) == Status::Ok);
    CHECK(cap::revoke(ut, 4) == Status::Again && !cap::has_children(ut));
    CHECK(cap::retype(ut, Type::Frame, 12, top, 12, 1, 4) == Status::Again && S(12)->type == Type::Null);
    unsigned c;
    CHECK(finish([&](unsigned n) { return cap::revoke(ut, n); }, c) == Status::Ok);
    CHECK(cap::retype(ut, Type::Frame, 12, top, 12, 1) == Status::Ok);
    for (Node* r : g_roots) if (r->type == Type::Untyped) CHECK(cap::revoke(r->at) == Status::Ok);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    uint64_t steps = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1000000;
    g_seed = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1;
    rng.seed(g_seed);
    memset(g_ram, 0xDD, kRam);
    // 根：一個 64 格的 CNode、五塊一般 Untyped（大小不一）、一塊裝置 Untyped
    static CapSlot roots[8];
    auto root = [&](int i, Type t, uint64_t off, unsigned bits, uint8_t flags) {
        cap::put_root(&roots[i], t, t == Type::CNode ? reinterpret_cast<uint64_t>(g_ram + off) : kPhys + off, bits, flags);
        m_add(&roots[i], nullptr, kPhys + off, t, bits, 15, 0, flags);
    };
    memset(g_ram, 0, 256 * 64);
    root(0, Type::CNode, 0, 8, 0);
    root(1, Type::Untyped, 1 << 20, 19, 0);
    root(2, Type::Untyped, 1 << 21, 20, 0);
    root(3, Type::Untyped, 0x10000, 16, 0);
    root(4, Type::Untyped, 0x20000, 12, 0);
    root(5, Type::Untyped, 0x40000, 14, cap::kFlagDevice);
    directed();
    compare(true);
    for (g_step = 1; g_step <= steps; ++g_step) {
        uint64_t r = rnd(100);
        if (r < 38) do_retype(), ++g_stat[0];
        else if (r < 66) do_derive(), ++g_stat[1];
        else if (r < 78) do_move(), ++g_stat[2];
        else if (r < 95) do_delete(), ++g_stat[3];
        else if (r < 98) do_revoke(), ++g_stat[4];
        else if (r < 99) do_interleaved(), ++g_stat[5];
        compare(g_step % 16 == 0);
        m_flush();
    }
    static const char* const names[] = {"retype", "copy/mint", "move", "delete", "revoke", "穿插"};
    printf("通過 %llu 步（種子 %llu）：最多同時 %u 個權能；", (unsigned long long)steps, (unsigned long long)g_seed, g_max_caps);
    for (int i = 0; i < 6; ++i) printf("%s %llu/%llu ", names[i], (unsigned long long)g_ok[i], (unsigned long long)g_stat[i]);
    printf("；分好幾次才撤完 %llu、撤銷時連自己一起沒了 %llu、連帶刪除 %llu\n", (unsigned long long)g_again, (unsigned long long)g_aborted, (unsigned long long)g_cascade);
}
