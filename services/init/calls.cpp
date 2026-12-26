// Zeton z-init — <call to="…">：一支服務對另一支做 Call（階段二 §3 原則 3、§4.2）
//
// 每一對有一個窗口（svc::kCallPages 頁）：第一頁是請求和回覆，後面是資料。窗口和端點都不屬於任何一支：誰重啟都還是同一份。
// 提供的那支死了：已經送到的，回覆的權能跟著它消失，叫的人收到 Aborted；還在排隊的，等它回來再收。
// 它不會再回來（放棄了、收掉了）：端點整個換新的，排隊的才放得開。
#include "init.h"

namespace zeton::zi {

namespace {
uint32_t page_of(int pair, bool caller) { return kCallPage + (uint32_t(pair) * 2 + caller) * svc::kCallPages; }
uint32_t nth(uint64_t set, int id) { return uint32_t(__builtin_popcountll(set & (bit(id) - 1))); } // id 在 set 裡排第幾個
uint64_t callers(int id) {
    uint64_t v = 0;
    for (int i = 0; i < g_count; ++i) if (g_services[i].may_call >> id & 1) v |= bit(i);
    return v;
}
bool give_entry(int from, int to) { // badge = 提供的那支眼中的第幾個，加一
    return call(base(from) + kCNode, Method::Mint, svc::kSlotCall + nth(g_services[from].may_call, to), kSelf, kServe + uint32_t(to), W, nth(callers(to), from) + 1) == Status::Ok;
}
bool new_entry(int id) { return make({0, kSharedUt, 0, 0}, Type::Endpoint, 0, kServe + uint32_t(id)); }
} // namespace
uint64_t callers_of(int id) { return callers(id); }

int call_pair(int from, int to) {
    int n = 0;
    for (int i = 0; i < g_count; ++i)
        for (int k = 0; k < g_count; ++k) {
            if (!(g_services[i].may_call >> k & 1)) continue;
            if (i == from && k == to) return n;
            ++n;
        }
    return -1;
}
bool calls_init() {
    const Space ram{0, biggest_ram(), 0, 0};
    for (int id = 0; id < g_count; ++id) {
        if (callers(id) && !new_entry(id)) return false;
        for (int to = 0; to < g_count; ++to)
            for (uint32_t i = 0; g_services[id].may_call >> to & 1 && i < svc::kCallPages; ++i)
                if (!make(ram, Type::Frame, 12, page_of(call_pair(id, to), false) + i)) return false;
    }
    return true;
}
bool calls_give(int id, Space& sp, svc::Boot& boot) {
    auto name = [](char (&d)[32], int from) { for (int i = 0; i < 32; ++i) d[i] = g_services[from].name[i]; };
    const uint64_t in = callers(id);
    if (in && call(base(id) + kCNode, Method::Mint, svc::kSlotServe, kSelf, kServe + uint32_t(id), R, 0) != Status::Ok) return g_why = "cannot give it its entry", false;
    for (int k = 0; k < g_count; ++k) {
        if (in >> k & 1) {
            auto& c = boot.client[boot.client_count];
            name(c.name, k);
            c.id = svc::number_of_index(uint32_t(k));
            for (uint32_t i = 0; i < svc::kCallPages; ++i)
                if (!map(sp, page_of(call_pair(k, id), false) + i, svc::kServeVa + (boot.client_count * svc::kCallPages + i) * kPage, R | W)) return false;
            ++boot.client_count;
        }
        if (!(g_services[id].may_call >> k & 1)) continue;
        name(boot.call[boot.call_count].name, k);
        const int pair = call_pair(id, k);
        for (uint32_t i = 0; i < svc::kCallPages; ++i)
            if (!map_copy(sp, page_of(pair, true) + i, page_of(pair, false) + i, svc::kCallVa + (boot.call_count * svc::kCallPages + i) * kPage, R | W)) return false;
        if (!give_entry(id, k)) return g_why = "cannot give it the entry of another service", false;
        ++boot.call_count;
    }
    return true;
}
void calls_take_back(int id) {
    for (int k = 0; k < g_count; ++k)
        for (uint32_t i = 0; i < svc::kCallPages; ++i) {
            if (g_services[k].may_call >> id & 1) call(g_own.space, Method::Unmap, page_of(call_pair(k, id), false) + i);
            if (g_services[id].may_call >> k & 1) call(kSelf, Method::Delete, page_of(call_pair(id, k), true) + i);
        }
}
void calls_gone(int id) {
    const uint64_t in = callers(id);
    if (!in) return;
    call(kSelf, Method::Revoke, kServe + uint32_t(id));
    call(kSelf, Method::Delete, kServe + uint32_t(id)); // 最後一份沒了：在等的都收到 Aborted
    if (!new_entry(id)) return;
    for (int k = 0; k < g_count; ++k) if (in >> k & 1) give_entry(k, id); // 沒在跑的失敗也沒關係：它啟動時會再拿
}

} // namespace zeton::zi
