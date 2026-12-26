// Zeton z-init — 在螢幕上看流程圖（階段二 §9.1）要 z-init 準備的：圖形頁、自己的狀態頁、給 z-chart 的對映、「哪一支是第幾號」
//
// 叫起、收掉 z-chart 走一般的 <invoke>（z-session.scxml），這裡不管。它不在了，圖形頁就標成沒有人在畫，看板自己回來。
#include "init.h"
#include "../../libs/text/text.h"
#include <zeton/flowchart.h>
#include <zeton/picture.h>

namespace zeton::zi {

static_assert(picture::kPages == kPicturePages && sizeof(picture::Side) * 2 == kPicturePages * kPage);
namespace {
picture::Head& head() { return *reinterpret_cast<picture::Head*>(kPictureVa); } // 只對映第一頁
svc::InitStatus& mine() { return *reinterpret_cast<svc::InitStatus*>(kInitStatusVa); }
const FileInfo* charts() { return find_file("services/charts.tbl"); }
struct Own { const scxml::Chart* chart; uint64_t sum; } g_charts[svc::Status::kMaxCopies];
uint32_t g_own_count = 0;
uint64_t g_life_sum = 0;

void put(char* d, size_t cap, const char* s) { size_t n = 0; for (; n + 1 < cap && s[n]; ++n) d[n] = s[n]; for (; n < cap; ++n) d[n] = 0; }
void innermost(const scxml::Chart* c, char (&out)[32]) {
    const auto& a = scxml::api();
    const scxml::Mask on = a.configuration(c);
    const char* id = "";
    for (int i = 0; i < a.state_count(c); ++i) if (on >> i & 1 && a.is_atomic(c, i) && a.state_id(c, i)) id = a.state_id(c, i);
    put(out, sizeof out, id);
}
} // namespace

void own_chart(const scxml::Chart* c, const char* text, size_t size) {
    for (uint32_t i = 0; i < g_own_count; ++i) if (g_charts[i].chart == c) { g_charts[i].sum = flow::sum(text, size); return; }
    if (g_own_count < svc::Status::kMaxCopies) g_charts[g_own_count++] = {c, flow::sum(text, size)};
}
void life_chart(const char* text, size_t size) { g_life_sum = flow::sum(text, size); }

bool picture_map() { return map_copy(g_own, 0, kPicture, kPictureVa, R | W) && map_copy(g_own, 0, kInitStatusPage, kInitStatusVa, R | W) && map_copy(g_own, 0, kInitStatusPage + 1, kInitStatusVa + kPage, R | W); }
static void write_status();
bool states_give(int id, Space& sp) { // <need states>：大家的狀態頁，都只能讀；圖形頁能寫
    if (!(g_services[id].need & kNeedStates)) return true;
    uint32_t next = kStatesCopy;
    auto copy = [&](uint32_t frame, uint64_t va, uint8_t rights) { return next < kStatesCopy + kStatesCopies && map_copy(sp, next++, frame, va, rights); };
    for (int i = 0; i < g_count; ++i) if (!copy(kOutside + uint32_t(i) * 4, svc::kAllStatusVa + uint64_t(i) * kPage, R)) return false;
    for (uint32_t i = 0; i < kInitStatusPages; ++i) if (!copy(kInitStatusPage + i, svc::kInitStatusVa + i * kPage, R)) return false;
    for (uint32_t i = 0; i < kPicturePages; ++i) if (!copy(kPicture + i, svc::kPictureVa + i * kPage, R | W)) return false;
    svc::InitStatus& s = mine();
    s.layouts = 0;
    for (uint32_t k = 0; k < kImages; ++k) {
        uint32_t frame;
        if (!image_layout(k, frame)) continue;
        for (uint32_t i = 0; i < 4; ++i) if (!copy(frame + i, svc::kLayoutVa + (k * 4 + i) * kPage, R)) return false;
        s.layouts |= 1u << k;
    }
    const FileInfo* f = charts();
    s.charts_size = f && f->pages <= kStatesCopy + kStatesCopies - next ? uint32_t(f->size) : 0;
    for (uint32_t i = 0; s.charts_size && i < f->pages; ++i) if (!copy(f->slot + i, svc::kChartsVa + i * kPage, R)) return false;
    write_status();
    return true;
}
void states_take_back(int id) {
    if (!(g_services[id].need & kNeedStates)) return;
    for (uint32_t i = 0; i < kStatesCopies; ++i) call(kSelf, Method::Delete, kStatesCopy + i);
    head().on = 0; // 沒有在用：畫面還給看板
}
void layouts_changed() { // 多了、少了一支服務，或換了檔案：重來一次才看得到。它回來時會再問要看哪一張
    if (const int id = find_need(kNeedStates); id >= 0 && life_in(id, "running")) restart(id);
}
static void write_status() {
    svc::InitStatus& s = mine();
    s.st.copies = g_own_count;
    for (uint32_t i = 0; i < g_own_count; ++i) {
        auto& c = s.st.copy[i];
        c.sum = g_charts[i].sum;
        put(c.chart, sizeof c.chart, scxml::api().name(g_charts[i].chart));
        char now[32];
        innermost(g_charts[i].chart, now);
        put(c.state, sizeof c.state, now);
    }
    s.life_sum = g_life_sum;
    for (int i = 0; i < kMaxServices; ++i) put(s.life[i], sizeof s.life[i], i < g_count && g_services[i].name[0] ? life_state(i) : ""), put(s.name[i], sizeof s.name[i], i < g_count ? g_services[i].name : "");
    s.width = board_open() ? g_info->fb_width : 0;
    s.height = board_open() ? text::picture_height(g_info->fb_height) : 0;
    s.why = board_open() ? svc::NoScreen::Fine : g_info->log_boot ? svc::NoScreen::Logging : svc::NoScreen::Absent;
    s.st.magic = svc::kStatusMagic;
}
void chart_tick() { if (const int who = find_need(kNeedStates); who >= 0 && table().e[who].state != State::Off) write_status(); } // 沒有人在看就不用寫
uint64_t chart_number(int id) { // 編號 | 有幾份圖 << 8 | 從第幾行開始 << 16。最後一份是它的 z-service
    const uint32_t made = id == kMaxServices ? g_own_count : status_of(id).copies, n = made < svc::Status::kMaxCopies ? made : svc::Status::kMaxCopies;
    return uint64_t(id == kMaxServices ? svc::kInitNumber : svc::number_of_index(uint32_t(id))) | uint64_t(id == kMaxServices ? (n ? n : 1) : (n ? n : 1) + 1) << 8 | uint64_t(head().top & 0xFFFF) << 16;
}
int chart_next(int from, int by) { // z-init 排在最後面
    for (int k = 1; k <= g_count + 1; ++k) {
        const int n = g_count + 1, at = ((from == kMaxServices ? g_count : from) + by * k % n + n) % n;
        if (at == g_count) return kMaxServices;
        if (g_services[at].name[0]) return at;
    }
    return kMaxServices;
}

} // namespace zeton::zi
