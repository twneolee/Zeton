// z-debugd 的工具：各服務的飛行紀錄，轉進 trace 裝置（模擬器的 SCXML 面板），故障時印出最後幾筆
#include "debugd.h"

namespace {
// ---- trace 裝置：格式見 zeton/trace.h。核心開機時也寫它，但插不進來：它的那一方是最低優先權；開到 idle 就不寫了 ----
volatile uint8_t* const g_trace = reinterpret_cast<volatile uint8_t*>(svc::kTraceVa);
void put(uint64_t v, int bytes) { for (int i = 0; i < bytes; ++i) g_trace[trace::kDataReg] = uint8_t(v >> (8 * i)); }
void puts(const char* s, uint32_t max) { for (uint32_t i = 0; i < max && s[i]; ++i) g_trace[trace::kDataReg] = uint8_t(s[i]); }
void commit() { *reinterpret_cast<volatile uint32_t*>(g_trace + trace::kCommitReg) = 1; }

constexpr uint8_t kFirstChart = 64 + 1; // 圖編號 = 64 + 服務編號（從 1 算起）；前面的是核心裡的模組
struct { uint64_t at; bool known; } g_seen[16];
struct { uint64_t phys; uint32_t size; } g_live[16]; // 我們起來以後才換的圖：dir() 裡還沒有

bool announce(uint32_t id, uint32_t from) { // 面板看到同一個編號再登記一次，就從頭來過
    const auto& e = dir().e[id];
    const bool live = from == 1 && g_live[id].phys;
    from = from == 1 && e.text[1] ? 1 : 0;
    const uint64_t text = live ? g_live[id].phys : e.text[from];
    g_seen[id].known = text;
    if (!g_seen[id].known) return false;
    put(uint8_t(trace::Type::Register), 1);
    put(kFirstChart + id, 1);
    put(text, 8);
    put(live ? g_live[id].size : e.size[from], 4);
    puts(e.name, 32);
    commit();
    return true;
}
// 中間漏掉了（自己剛重啟，舊的已經被蓋掉；或它寫得太快）：從它的狀態頁知道現在在哪些 state，從那裡接下去
void resync(uint32_t id, const svc::Flight& f) {
    const auto& s = *reinterpret_cast<const volatile svc::Status*>(svc::kAllStatusVa + id * 0x1000);
    g_seen[id].at = f.head;
    svc::fence();
    if (s.magic != svc::kStatusMagic || !announce(id, s.chart_from)) return;
    const uint64_t conf = s.configuration;
    for (uint32_t i = 0; i < 64; ++i) {
        if (!(conf >> i & 1)) continue;
        put(uint8_t(trace::Type::Enter), 1);
        put(kFirstChart + id, 1);
        put(i, 2);
        commit();
    }
}
const svc::Flight& flight(uint32_t id) { return *reinterpret_cast<const svc::Flight*>(svc::kAllFlightVa + id * 0x4000); }
struct Rec { svc::FlightRec r; char name[64]; svc::Body body; };
enum class Next : uint8_t { End, Ok, Lost };
Next next(uint32_t id, uint64_t& at, Rec& e) { // 從 at 讀一筆，往前走。服務自己寫的，可能寫壞：全部檢查
    const svc::Flight& f = flight(id);
    constexpr uint32_t N = svc::Flight::kBytes;
    const uint64_t head = f.head;
    if (at == head) return Next::End;
    if (head < at || head - at > N) return Next::Lost;
    svc::fence();
    auto copy = [&](uint8_t* d, uint64_t from, uint32_t len) { for (uint32_t i = 0; i < len; ++i) d[i] = static_cast<const volatile uint8_t*>(f.data)[(from + i) % N]; };
    copy(reinterpret_cast<uint8_t*>(&e.r), at, sizeof e.r);
    const uint64_t more = sizeof e.r + (e.r.len + 7u) / 8 * 8, size = more + (e.r.size + 7u) / 8 * 8;
    const bool good = e.r.type >= svc::kFlightStart && e.r.type <= uint8_t(trace::Type::Exec) && e.r.len <= 56 && e.r.size <= svc::kBodyMax && size <= head - at;
    e.body = {};
    if (good) {
        copy(reinterpret_cast<uint8_t*>(e.name), at + sizeof e.r, e.r.len);
        copy(e.body.b, at + more, e.body.size = e.r.size);
    }
    svc::fence();
    if (!good || f.reserve - at > N) return Next::Lost; // 寫壞了，或讀到一半被蓋掉
    e.name[e.r.len] = 0;
    at += size;
    return Next::Ok;
}

} // namespace

void trace_chart(uint32_t id, uint64_t phys, uint32_t size) { g_live[id] = {phys, size}; }
bool forward(uint32_t id) { // true = 還有
    for (int n = 0; n < 256; ++n) { // 一次最多這麼多，別的服務和日誌才輪得到
        Rec e;
        switch (next(id, g_seen[id].at, e)) {
        case Next::End: return false;
        case Next::Lost: resync(id, flight(id)); return false;
        case Next::Ok: break;
        }
        if (e.r.chart) continue; // 子圖還沒有送
        if (e.r.type == svc::kFlightStart) { announce(id, e.r.a); continue; }
        if (!g_seen[id].known) continue;
        const auto type = trace::Type(e.r.type);
        put(e.r.type, 1);
        put(kFirstChart + id, 1);
        if (type == trace::Type::Event) put(e.r.a, 1);
        else if (type != trace::Type::Error) put(e.r.a, 2);
        if (type == trace::Type::Transition) put(e.r.b, 2);
        if (type == trace::Type::Event || type == trace::Type::Transition || type == trace::Type::Error) puts(e.name, 56);
        const auto* def = type == trace::Type::Event && e.body.size ? svc::find_message(msg::kDefs, e.name) : nullptr;
        if (char text[256]; def && svc::format(*def, e.body.b, text, sizeof text)) { put(0, 1); puts(text, sizeof text); } // 帶的內容，照 zeton/msg/*.proto 寫成文字
        commit();
    }
    return true;
}

// ---- 倒帶：故障時印出最後幾筆 ----
static uint64_t g_walk[16]; // 每支服務留一個落後幾 KB 的位置：紀錄長短不一，只能從某一筆的開頭往後讀
void keep_place(uint32_t id) {
    constexpr uint32_t N = svc::Flight::kBytes;
    if (flight(id).head - g_walk[id] < N / 2) return;
    for (Rec e; flight(id).head - g_walk[id] > N / 4;)
        if (next(id, g_walk[id], e) != Next::Ok) { g_walk[id] = flight(id).head; return; }
}
void say_last(uint32_t id) {
    char last[6][64];
    uint32_t n = 0;
    uint64_t at = g_walk[id];
    for (Rec e; next(id, at, e) == Next::Ok;) {
        const auto t = trace::Type(e.r.type);
        const char* what = e.r.chart ? nullptr : e.r.type == svc::kFlightStart ? "(start)" : t == trace::Type::Event || t == trace::Type::Enter ? e.name : nullptr;
        if (!what) continue;
        char(&d)[64] = last[n++ % 6];
        uint32_t k = 0;
        if (t == trace::Type::Event) d[k++] = '!';
        for (; *what && k < 20; ++what) d[k++] = *what >= ' ' && *what < 127 ? *what : '?';
        d[k] = 0;
    }
    Text line;
    line.s(dir().e[id].name).s(" last did (! = event):");
    for (uint32_t i = n > 6 ? n - 6 : 0; i < n; ++i) line.s(" ").s(last[i % 6]);
    zt::log(line.b);
}
void trace_reset() { if (dir().trace) commit(); }
void trace_stopped(uint32_t id) {
    if (!dir().trace) return;
    while (forward(id)) {} // 停下來以前的先送完
    const auto& s = status(id);
    put(uint8_t(trace::Type::Stopped), 1);
    put(kFirstChart + id, 1);
    put(uint32_t(s.stopped), 1);
    puts(const_cast<const char*>(s.event), sizeof s.event);
    commit();
}
