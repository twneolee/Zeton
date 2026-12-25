// Zeton — 讀一支服務的飛行紀錄（z-debugd、z-init 共用）。服務自己寫的，可能寫壞或正在蓋掉：每一筆都檢查
#pragma once
#include <zeton/scxml/api.h>
#include <zeton/service_abi.h>

namespace zeton::svc {
struct FlightEntry { FlightRec r; char name[64]; Body body; };
enum class FlightNext : uint8_t { End, Ok, Lost };
inline FlightNext flight_next(const Flight& f, uint64_t& at, FlightEntry& e) { // 從 at 讀一筆，往前走
    constexpr uint32_t N = Flight::kBytes;
    const uint64_t head = f.head;
    if (at == head) return FlightNext::End;
    if (head < at || head - at > N) return FlightNext::Lost;
    fence();
    auto copy = [&](uint8_t* d, uint64_t from, uint32_t len) { for (uint32_t i = 0; i < len; ++i) d[i] = static_cast<const volatile uint8_t*>(f.data)[(from + i) % N]; };
    copy(reinterpret_cast<uint8_t*>(&e.r), at, sizeof e.r);
    const uint64_t more = sizeof e.r + (e.r.len + 7u) / 8 * 8, size = more + (e.r.size + 7u) / 8 * 8;
    const bool good = e.r.type >= kFlightStart && e.r.type <= uint8_t(scxml::Trace::Exec) && e.r.len <= 56 && e.r.size <= kBodyMax && size <= head - at;
    e.body = {};
    if (good) {
        copy(reinterpret_cast<uint8_t*>(e.name), at + sizeof e.r, e.r.len);
        copy(e.body.b, at + more, e.body.size = e.r.size);
    }
    fence();
    if (!good || f.reserve - at > N) return FlightNext::Lost; // 寫壞了，或讀到一半被蓋掉
    e.name[e.r.len] = 0;
    at += size;
    return FlightNext::Ok;
}
// 往回約 back 個 byte，找一筆的開頭：紀錄長短不一，所以一格一格試，能剛好走到最後的才算。找不到就是最後
inline uint64_t flight_back(const Flight& f, uint64_t back) {
    const uint64_t head = f.head;
    if (back > Flight::kBytes / 2) back = Flight::kBytes / 2;
    FlightEntry e;
    for (uint64_t from = head > back ? (head - back) / 8 * 8 : 0; from < head; from += 8) {
        uint64_t at = from;
        while (at < head && flight_next(f, at, e) == FlightNext::Ok) {}
        if (at >= head) return from;
    }
    return head;
}
} // namespace zeton::svc
