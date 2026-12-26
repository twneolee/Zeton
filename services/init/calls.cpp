// Zeton z-init — <call to="…">：一支服務對另一支做 Call（階段二 §3 原則 3、§4.2）
//
// 每一對有一個窗口（svc::kCallPages 頁）：第一頁是請求和回覆，後面是資料。窗口和端點都不屬於任何一支：誰重啟都還是同一份。
// 提供的那支死了：已經送到的，回覆的權能跟著它消失，叫的人收到 Aborted；還在排隊的，等它回來再收。
// 它不會再回來（放棄了、收掉了）：端點整個換新的，排隊的才放得開。
#include "init.h"

namespace zeton::zi {

namespace {
uint32_t page_of(int pair, bool caller) { return kCallPage + (uint32_t(pair) * 2 + caller) * svc::kCallPages; }
uint64_t callers(int id) {
    uint64_t v = 0;
    for (uint32_t k = 0; k < svc::kMaxClients; ++k) if (const int c = client_at(id, k); c >= 0) v |= bit(c);
    return v;
}
bool give_entry(int from, int to) { // badge = 提供的那支眼中的第幾個，加一
    return call(base(from) + kCNode, Method::Mint, svc::kSlotCall + uint32_t(callee_slot(from, to)), kSelf, kServe + uint32_t(to), W, uint32_t(client_slot(to, from)) + 1) == Status::Ok;
}
bool new_entry(int id) { return make({0, kSharedUt, 0, 0}, Type::Endpoint, 0, kServe + uint32_t(id)); }
} // namespace
uint64_t callers_of(int id) { return callers(id); }

bool calls_ready(int from, int to) { // 端點和窗口：用過的留著
    return ensure(kSharedUt, Type::Endpoint, 0, kServe + uint32_t(to), 1) && ensure(biggest_ram(), Type::Frame, 12, page_of(call_pair(from, to), false), svc::kCallPages);
}
bool give_client(int id, uint32_t k, Space& sp, svc::Boot& boot) { // 別人叫我的窗口
    const int from = client_at(id, k);
    auto& c = boot.client[k];
    c.id = svc::number_of_index(uint32_t(from));
    for (uint32_t i = 0; i < svc::kCallPages; ++i)
        if (!map(sp, page_of(call_pair(from, id), false) + i, svc::kServeVa + (k * svc::kCallPages + i) * kPage, R | W)) return false;
    for (int i = 0; i < 32; ++i) c.name[i] = g_services[from].name[i];
    if (boot.client_count > k) return true;
    if (!boot.client_count && call(base(id) + kCNode, Method::Mint, svc::kSlotServe, kSelf, kServe + uint32_t(id), R, 0) != Status::Ok) return g_why = "cannot give it its entry", false; // 之後客戶走了也留著：它還在上面等
    svc::fence();
    boot.client_count = k + 1;
    return true;
}
bool give_callee(int id, uint32_t k, Space& sp, svc::Boot& boot) {
    const int to = callee_at(id, k);
    const int pair = call_pair(id, to);
    for (uint32_t i = 0; i < svc::kCallPages; ++i)
        if (!map_copy(sp, page_of(pair, true) + i, page_of(pair, false) + i, svc::kCallVa + (k * svc::kCallPages + i) * kPage, R | W)) return false;
    call(base(id) + kCNode, Method::Delete, svc::kSlotCall + k);
    if (!give_entry(id, to)) return g_why = "cannot give it the entry of another service", false;
    for (int i = 0; i < 32; ++i) boot.call[k].name[i] = g_services[to].name[i];
    svc::fence();
    if (boot.call_count <= k) boot.call_count = k + 1;
    return true;
}
bool calls_give(int id, Space& sp, svc::Boot& boot) {
    for (uint32_t k = 0; k < svc::kMaxClients; ++k) if (client_at(id, k) >= 0 && !give_client(id, k, sp, boot)) return false;
    for (uint32_t k = 0; k < svc::kMaxCalls; ++k) if (callee_at(id, k) >= 0 && !give_callee(id, k, sp, boot)) return false;
    return true;
}
void take_client(int id, uint32_t k) { for (uint32_t i = 0; i < svc::kCallPages; ++i) call(g_own.space, Method::Unmap, page_of(call_pair(client_at(id, k), id), false) + i); }
void take_callee(int id, uint32_t k) { for (uint32_t i = 0; i < svc::kCallPages; ++i) call(kSelf, Method::Delete, page_of(call_pair(id, callee_at(id, k)), true) + i); call(base(id) + kCNode, Method::Delete, svc::kSlotCall + k); }
void calls_take_back(int id) {
    for (uint32_t k = 0; k < svc::kMaxClients; ++k) if (client_at(id, k) >= 0) take_client(id, k);
    for (uint32_t k = 0; k < svc::kMaxCalls; ++k) if (callee_at(id, k) >= 0) take_callee(id, k);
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
