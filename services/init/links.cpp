// Zeton z-init — 誰和誰有往來、用第幾格（階段二 §4.5）
//
// 執行中會加入、移除服務，所以編號不能每次照清單數：正在跑的服務手上那幾格不能換位置。配好的記在共用的頁，換人接手照著用。
// 物件（頁框、訊號、端點）第一次用到時才切，之後留著給下一支用同一格的：加入、移除幾次，用量都一樣。
#include "init.h"

namespace zeton::zi {

namespace {
struct Pair { volatile uint8_t from, to; };                    // 服務編號（從 1 算起）；0 = 沒有用
struct Links {
    volatile uint8_t peer[kMaxServices][svc::kMaxPeers];       // 第 k 個往來對象
    volatile uint8_t callee[kMaxServices][svc::kMaxCalls];     // 我可以叫的第 k 支
    volatile uint8_t client[kMaxServices][svc::kMaxClients];   // 可以叫我的第 k 支
    Pair channel[kMaxChannels], pair[kMaxCallPairs];
};
static_assert(sizeof(Links) <= kPage);
Links& all() { return *reinterpret_cast<Links*>(kLinksVa); }
uint32_t g_made = 0;

template <size_t N> int where(const volatile uint8_t (&set)[N], int id) { for (size_t k = 0; k < N; ++k) if (set[k] == id + 1) return int(k); return -1; }
template <size_t N> bool put(volatile uint8_t (&set)[N], int id) {
    if (where(set, id) >= 0) return true;
    for (auto& s : set) if (!s) { s = uint8_t(id + 1); return true; }
    return g_why = "too many partners", false;
}
template <size_t N> int find(const Pair (&set)[N], int from, int to) { for (size_t k = 0; k < N; ++k) if (set[k].from == from + 1 && set[k].to == to + 1) return int(k); return -1; }
template <size_t N> bool put(Pair (&set)[N], int from, int to) {
    if (find(set, from, to) >= 0) return true;
    for (auto& p : set) if (!p.from) { p.to = uint8_t(to + 1); svc::fence(); p.from = uint8_t(from + 1); return true; }
    return g_why = "too many channels", false;
}
} // namespace

bool links_map() { return map_copy(g_own, 0, kLinksPage, kLinksVa, R | W); }
int peer_at(int id, uint32_t k) { return int(all().peer[id][k]) - 1; }
int callee_at(int id, uint32_t k) { return int(all().callee[id][k]) - 1; }
int client_at(int id, uint32_t k) { return int(all().client[id][k]) - 1; }
int peer_slot(int id, int other) { return where(all().peer[id], other); }
int callee_slot(int id, int other) { return where(all().callee[id], other); }
int client_slot(int id, int other) { return where(all().client[id], other); }
int channel(int from, int to) { return find(all().channel, from, to); }
int call_pair(int from, int to) { return find(all().pair, from, to); }

bool ensure(uint32_t from, Type t, unsigned bits, uint32_t slot, uint32_t n) { // 已經有了就用原來的
    const Status r = call(from, Method::Retype, t, bits, kSelf, slot, n);
    if (r == Status::Ok) g_made += n;
    return r == Status::Ok || r == Status::SlotBusy || (g_why = "out of memory", false);
}
uint32_t objects_made() { return g_made; }

static bool wipe(uint32_t frame, uint32_t n = 1) { // 上一對留下的內容不給下一對看
    for (uint32_t i = 0; i < n; ++i) {
        if (!map(g_own, frame + i, kTempVa, R | W)) return false;
        memset(reinterpret_cast<void*>(kTempVa), 0, kPage);
        if (call(g_own.space, Method::Unmap, frame + i) != Status::Ok) return g_why = "cannot unmap", false;
    }
    return true;
}
static bool new_channel(int from, int to) {
    if (channel(from, to) >= 0) return true;
    if (!put(all().channel, from, to)) return false;
    const uint32_t frame = kChannel + uint32_t(channel(from, to));
    return ensure(kSharedUt, Type::Frame, 12, frame, 1) && wipe(frame);
}
static bool new_call(int from, int to) {
    if (!put(all().callee[from], to) || !put(all().client[to], from)) return false;
    if (call_pair(from, to) >= 0) return true;
    return put(all().pair, from, to) && calls_ready(from, to) && wipe(kCallPage + uint32_t(call_pair(from, to)) * 2 * svc::kCallPages, svc::kCallPages);
}
bool link_service(int id) { // 它和清單上（或已經加入的）每一支的往來，兩個方向
    for (int k = 0; k < g_count; ++k) {
        const Service &a = g_services[id], &b = g_services[k];
        const bool out = a.may_send >> k & 1, in = b.may_send >> id & 1;
        if ((out || in) && (!put(all().peer[id], k) || !put(all().peer[k], id))) return false;
        if (out && !new_channel(id, k)) return false;
        if (in && !new_channel(k, id)) return false;
        if (a.may_call >> k & 1 && !new_call(id, k)) return false;
        if (b.may_call >> id & 1 && !new_call(k, id)) return false;
    }
    return true;
}
void unlink_service(int id) {
    for (auto& set : all().peer) for (auto& s : set) if (s == id + 1) s = 0;
    for (auto& set : all().callee) for (auto& s : set) if (s == id + 1) s = 0;
    for (auto& set : all().client) for (auto& s : set) if (s == id + 1) s = 0;
    for (auto& s : all().peer[id]) s = 0;
    for (auto& s : all().callee[id]) s = 0;
    for (auto& s : all().client[id]) s = 0;
    for (auto& p : all().channel) if (p.from == id + 1 || p.to == id + 1) p.from = 0;
    for (auto& p : all().pair) if (p.from == id + 1 || p.to == id + 1) p.from = 0;
}
uint64_t neighbors(int id) {
    uint64_t v = 0;
    for (int k = 0; k < g_count; ++k) if (peer_slot(id, k) >= 0 || callee_slot(id, k) >= 0 || client_slot(id, k) >= 0) v |= bit(k);
    return v;
}

} // namespace zeton::zi
