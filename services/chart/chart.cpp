// z-chart — class chart：z-chart.scxml，在螢幕上畫流程圖，現在的 state 會亮（階段二 §9.1）
//
// 位置建置時就排好了（charts.tbl；後來加的、換版的帶自己的 .layout），這裡只決定顏色、捲到哪裡，寫成圖形頁（zeton/picture.h）給 z-gfx 畫。
// 只能看：狀態頁、自己的圖以外什麼都碰不到。那些是別的服務寫的，所以名稱、編號、位移都先檢查才拿來用。
#include "../../libs/text/text.h"
#include <zeton/flowchart.h>
#include <zeton/picture.h>
#include <zeton/service.h>
#include <zeton/service_abi.h>
#include <zeton/words.h>

ZT_CHART("z-chart.scxml")

using namespace zeton;
using picture::Color, picture::Kind;

class chart {
    static constexpr int kHead = 30, kRow = text::kGlyphH; // 標題那一條多高；捲動的一行
    msg::session::view want{};                     // 要看哪一張
    flow::Chart plan{};                            // 排好的位置；file == nullptr 就是沒有
    const uint8_t* file = nullptr;
    uint64_t sum = 0;                              // 正在看的那一份圖的檢查碼；0 = 看的時候它沒有在跑
    const char* why = "";                          // 沒有圖可以看的原因
    bool visible = false;
    msg::chart::failed reason{};

    // ---- 狀態頁：抄出來，看不懂的字變成結尾 ----
    struct Now { uint64_t sum; char name[32], state[32], event[48]; } now{}, last{}; // name 是圖的名稱。sum = 0：沒有在跑
    static const svc::InitStatus& init() { return *reinterpret_cast<const svc::InitStatus*>(svc::kInitStatusVa); }
    template <size_t N> static void grab(char (&d)[N], const char* s, size_t n) {
        size_t i = 0;
        for (; i < N - 1 && i < n; ++i) { const char c = static_cast<const volatile char*>(s)[i]; if (c <= ' ' || c > 126) break; d[i] = c; }
        for (; i < N; ++i) d[i] = 0;
    }
    static void put(char (&d)[32], const char* s) { size_t i = 0; for (; s[i] && i < 31; ++i) d[i] = s[i]; for (; i < 32; ++i) d[i] = 0; }
    int index() const { return want.service == svc::kInitNumber ? int(svc::kMaxServices) : svc::index_of_number(want.service, svc::kMaxServices); }
    const svc::Status& status() const { return want.service == svc::kInitNumber ? init().st : *reinterpret_cast<const svc::Status*>(svc::kAllStatusVa + uint64_t(index()) * 0x1000); }
    static uint32_t listed(const svc::Status& s) { const uint32_t n = reinterpret_cast<const volatile uint32_t&>(s.copies); return n < svc::Status::kMaxCopies ? n : svc::Status::kMaxCopies; }
    bool life() const { const uint32_t n = listed(status()); return want.service != svc::kInitNumber && want.copy == (n ? n : 1) + 1; } // 最後一份：z-init 替它跑的 z-service
    void look_at(Now& n) const {
        n = {};
        const int id = index();
        if (id < 0) return;
        if (life()) {
            n.sum = init().life_sum;
            put(n.name, "z-service");
            grab(n.state, init().life[id], sizeof init().life[id]);
            return;
        }
        const svc::Status& s = status();
        if (!want.copy || want.copy > listed(s)) return;
        const auto& c = s.copy[want.copy - 1];
        n.sum = reinterpret_cast<const volatile uint64_t&>(c.sum);
        grab(n.name, c.chart, sizeof c.chart);
        grab(n.state, c.state, sizeof c.state);
        if (want.copy == 1) { grab(n.event, s.event, sizeof s.event); if (!n.event[0]) grab(n.event, s.last, sizeof s.last); }
    }
    void service_name(char (&d)[32]) const {
        if (want.service == svc::kInitNumber) return put(d, "z-init");
        if (index() < 0) return put(d, "?");
        grab(d, init().name[index()], sizeof init().name[0]);
    }

    // ---- 排好的位置 ----
    template <class T> const T* at(uint32_t offset) const { return reinterpret_cast<const T*>(file + offset); }
    const flow::Header& header() const { return *at<flow::Header>(0); }
    static bool sound(const uint8_t* f, uint64_t room) { // 後來加的服務帶來的也不能讓我們讀到外面去
        const auto& h = *reinterpret_cast<const flow::Header*>(f);
        if (room < sizeof h || h.magic != flow::kMagic || h.version != flow::kVersion || h.size > room || h.size <= sizeof h || f[h.size - 1]) return false;
        auto fits = [&](uint32_t off, uint32_t n, uint32_t each) { return off % 8 == 0 && off >= sizeof h && off <= h.size && uint64_t(n) * each <= h.size - off; };
        if (!fits(h.charts, h.chart_count, sizeof(flow::Chart)) || !fits(h.states, h.state_count, sizeof(flow::State)) || !fits(h.items, h.item_count, sizeof(flow::Item)) || h.text < sizeof h || h.text >= h.size) return false;
        for (uint32_t i = 0; i < h.chart_count; ++i) {
            const auto& c = reinterpret_cast<const flow::Chart*>(f + h.charts)[i];
            if (c.name[31] || c.state > h.state_count || c.state_count > h.state_count - c.state || c.item > h.item_count || c.item_count > h.item_count - c.item) return false;
        }
        for (uint32_t i = 0; i < h.state_count; ++i) if (reinterpret_cast<const flow::State*>(f + h.states)[i].id[31]) return false;
        for (uint32_t i = 0; i < h.item_count; ++i) if (reinterpret_cast<const flow::Item*>(f + h.items)[i].text >= h.size - h.text) return false;
        return true;
    }
    const flow::State& state(uint32_t i) const { return at<flow::State>(header().states)[plan.state + i]; }
    // 用檢查碼找；沒有在跑就沒有檢查碼，看建置時的那一張。stale：有同名的，可是不是同一份
    bool find(const char* name, bool& stale) {
        file = nullptr;
        for (uint32_t k = 0; k <= 32; ++k) {
            const uint8_t* f;
            uint64_t room;
            if (!k) f = reinterpret_cast<const uint8_t*>(svc::kChartsVa), room = init().charts_size;
            else if (init().layouts >> (k - 1) & 1) f = reinterpret_cast<const uint8_t*>(svc::kLayoutVa + (k - 1) * 0x4000), room = 0x4000;
            else continue;
            if (!room || !sound(f, room)) continue;
            const auto& h = *reinterpret_cast<const flow::Header*>(f);
            for (uint32_t i = 0; i < h.chart_count; ++i) {
                const auto& c = reinterpret_cast<const flow::Chart*>(f + h.charts)[i];
                if (!zt::same(c.name, name)) continue;
                if (sum && c.sum != sum) { stale = true; continue; }
                file = f;
                plan = c;
                return true;
            }
        }
        return false;
    }
    bool screen() { // 能不能畫
        const auto no = reinterpret_cast<const volatile svc::NoScreen&>(init().why);
        if (init().st.magic == svc::kStatusMagic && no == svc::NoScreen::Fine) return true;
        reason.reason = uint8_t(no == svc::NoScreen::Logging ? msg::chart::FAIL_REASON_LOGGING : msg::chart::FAIL_REASON_NO_SCREEN);
        return false;
    }

    // ---- 寫圖形頁 ----
    uint32_t count = 0;
    static picture::Side* sides() { return reinterpret_cast<picture::Side*>(svc::kPictureVa); }
    picture::Side& side() { return sides()[(sides()[0].head.turn + 1) & 1]; } // 沒有人在看的那一份
    int width() const { return int(init().width); }
    int height() const { return int(init().height); }
    void add(Kind k, Color c, int x, int y, int w, int h) { if (count < picture::kItems) side().item[count++] = {k, c, int16_t(x), int16_t(y), uint16_t(w), uint16_t(h), 0, {}}; }
    int write(Color c, int x, int y, const char* s) { // 回傳寫到哪裡。長的切成好幾段
        while (*s && count < picture::kItems && x < width()) {
            picture::Item it{Kind::Text, c, int16_t(x), int16_t(y), 0, 0, 0, {}};
            while (*s) {
                words::Utf8 one;
                uint32_t code, n = 0;
                do code = one.take(uint8_t(s[n++])); while (code == words::Utf8::kMore && s[n]);
                if (it.n + n > sizeof it.text) break;
                for (; n; --n) it.text[it.n++] = *s++;
                x += code < 0x80 ? text::kGlyphW : 2 * text::kGlyphW;
            }
            side().item[count++] = it;
        }
        return x;
    }
    int most() const { const int v = plan.height - (height() - kHead); return v > 0 ? v : 0; }
    int current() const { for (uint32_t i = 0; now.sum && i < plan.state_count; ++i) if (zt::same(state(i).id, now.state)) return int(i); return -1; }
    int top = 0;
    void begin() { count = 0; }
    void finish(int line) {
        side().head.count = count;
        sides()[0].head.top = uint32_t(line);
        svc::fence();
        sides()[0].head.turn = sides()[0].head.turn + 1;
        svc::fence();
        sides()[0].head.on = 1;
    }
    void title(const char* extra) {
        char name[32];
        service_name(name);
        add(Kind::Fill, Color::Panel, 0, 0, width(), kHead - 4);
        const Color c = now.sum ? Color::Good : Color::Warn;
        int x = write(c, 8, 4, name);
        if (now.name[0] && !zt::same(now.name, name)) { x = write(c, x, 4, " / "); x = write(c, x, 4, now.name); }
        char part[8] = " (?/?)"; // 第幾份
        part[2] = char('0' + want.copy % 10);
        const uint32_t whole = listed(status()) + (want.service == svc::kInitNumber ? 0 : 1);
        if (want.copy < 10 && whole < 10 && index() >= 0) { part[4] = char('0' + whole); x = write(Color::Dim, x, 4, part); }
        x = write(c, x, 4, "：");
        x = write(c, x, 4, now.state[0] ? now.state : life() ? "?" : init_life());
        if (now.event[0]) { x = write(Color::Text, x, 4, "，上一個 event 是 "); x = write(Color::Text, x, 4, now.event); }
        const uint32_t all = reinterpret_cast<const volatile uint32_t&>(status().copies);
        if (index() >= 0 && all > svc::Status::kMaxCopies) {
            char n[12] = {};
            int k = 11;
            for (uint32_t v = all - svc::Status::kMaxCopies; v || k == 11; v /= 10) n[--k] = char('0' + v % 10);
            x = write(Color::Dim, x, 4, "。還有 "); x = write(Color::Dim, x, 4, n + k); x = write(Color::Dim, x, 4, " 份圖沒有列出來");
        }
        write(Color::Warn, x, 4, extra);
    }
    const char* init_life() { // 沒有在跑：它的 z-service 在哪裡
        static char s[32];
        if (index() < 0 || want.service == svc::kInitNumber) return "-";
        grab(s, init().life[index()], sizeof init().life[0]);
        return s;
    }
    void draw() { // 整張
        begin();
        const int cur = current(), W = width(), H = height();
        if (want.top) top = int(want.top - 1) * kRow;
        else if (cur >= 0) top = state(uint32_t(cur)).y + state(uint32_t(cur)).height / 2 - (H - kHead) / 2; // 現在的 state 放中間
        top = top > most() ? most() : top < 0 ? 0 : top;
        uint64_t inside[4] = {}; // 包著現在這個 state 的
        for (int p = cur, n = 0; p >= 0 && p < 256 && uint32_t(p) < plan.state_count && n < 64; p = state(uint32_t(p)).parent, ++n) inside[p / 64] |= 1ull << (p % 64);
        const int dx = plan.width < W ? (W - plan.width) / 2 : 0, dy = kHead - top;
        for (uint32_t i = 0; i < plan.item_count; ++i) {
            const flow::Item& it = at<flow::Item>(header().items)[plan.item + i];
            const int x = it.x + dx, y = it.y + dy, h = it.h > 0 ? it.h : flow::kH;
            if (y + h + 8 < kHead || y - 8 > H) continue;
            const bool here = int(it.state) == cur, in = it.state < 256 && inside[it.state / 64] >> (it.state % 64) & 1;
            const char* words = at<char>(header().text + it.text);
            switch (it.kind) {
            case flow::Kind::Box:
                add(Kind::Fill, here ? Color::GoodPanel : Color::Panel, x, y, it.w, it.h);
                add(Kind::Frame, here ? Color::Good : Color::Line, x, y, it.w, it.h);
                break;
            case flow::Kind::Frame: add(Kind::Frame, in ? Color::Good : Color::Line, x, y, it.w, it.h); break;
            case flow::Kind::Line: add(Kind::Fill, in ? Color::Good : Color::Line, x, y, it.w, it.h); break;
            case flow::Kind::Arrow: add(Kind::Arrow, in ? Color::Good : Color::Dim, x, y, it.dir, 0); break;
            case flow::Kind::Label:
                if (it.w) add(Kind::Fill, Color::Back, x - 3, y, it.w + 6, it.h); // 線從字後面過
                write(in ? Color::Text : Color::Dim, x, y, words);
                break;
            case flow::Kind::Name: write(here ? Color::Good : Color::Text, x, y, words); break;
            case flow::Kind::Note: write(here ? Color::Text : Color::Dim, x, y, words); break;
            }
        }
        title("");
        finish(top / kRow + 1);
    }
    void list() { // 沒有圖：原因，和它自己那張圖有哪些 state
        begin();
        const int H = height();
        write(Color::Warn, 8, kHead + 4, why);
        const svc::Status& s = status();
        const char* names = s.names;
        int y = kHead + 4 + 2 * kRow, skip = want.top ? int(want.top) - 1 : 0;
        uint32_t i = 0;
        const bool have = index() >= 0 && want.copy == 1 && now.sum;
        while (have && i + 2 < sizeof s.names && names[i] && y + kRow <= H) {
            const int depth = names[i++] - '0';
            char id[32];
            grab(id, names + i, sizeof s.names - i);
            while (i < sizeof s.names && names[i]) ++i;
            ++i;
            if (skip-- > 0) continue;
            const bool here = zt::same(id, now.state);
            write(here ? Color::Good : Color::Dim, 8, y, here ? ">" : " ");
            write(here ? Color::Good : Color::Text, 8 + (2 + 2 * (depth > 0 && depth < 9 ? depth : 0)) * text::kGlyphW, y, id);
            y += kRow;
        }
        title("");
        finish(want.top ? int(want.top) : 1);
    }

    void turn() { // 又說了一次要看哪一張
        const auto v = zt::get<msg::session::view>();
        const bool same = v.service == want.service && v.copy == want.copy;
        const bool moved = v.top != want.top;
        want = v;
        if (!same) return zt::post("view.changed");
        if (moved) paint();
    }
    void paint() { if (file) draw(); else list(); }

  public:
    void fill(msg::chart::failed& m) { m = reason; }

    ZT_ENTER(chart, asking) { zt::timeout(1000); }
    ZT_ON(chart, asking, session_view) { want = zt::get<msg::session::view>(); }
    ZT_ENTER(chart, loading) {
        file = nullptr;
        top = 0;
        if (!screen()) return zt::post("error.screen");
        look_at(now);
        last = now;
        sum = now.sum;
        if (!now.name[0]) service_name(now.name); // 還沒跑過：主圖通常和服務同名
        bool stale = false;
        if (find(now.name, stale)) return zt::post("done");
        why = stale ? "圖換過了，沒有新的位置，所以畫不出來。現在有這些 state：" : sum ? "沒有這張圖排好的位置（加進來時沒有帶 .layout）。現在有這些 state：" : "這一份圖沒有在跑，也沒有排好的位置";
        zt::post("error.layout");
    }
    ZT_ENTER(chart, showing) { visible = true; draw(); }
    ZT_EXIT(chart, showing) { visible = false; }
    ZT_ON(chart, showing, session_view) { turn(); }
    ZT_ENTER(chart, blank) { visible = true; list(); }
    ZT_EXIT(chart, blank) { visible = false; }
    ZT_ON(chart, blank, session_view) { turn(); }
    ZT_ENTER(chart, refused) {
        zt::timeout(1000);
        sides()[0].head.on = 0;
    }

    void look() { // 每 100 ms
        if (!visible) return;
        if (!screen()) return zt::post("error.screen");
        Now n;
        look_at(n);
        if (n.sum && n.sum != sum) return zt::post("file.changed"); // 換了圖，或本來沒有在跑、現在有了
        if (zt::same(n.state, last.state) && zt::same(n.event, last.event) && n.sum == last.sum) return;
        last = n;
        char name[32];
        put(name, now.name);
        now = n;
        if (!now.name[0]) put(now.name, name);
        paint();
    }
};

int main() {
    zt::poll([] { zt::self<chart>().look(); }, 100);
    return zt::run<chart>();
}
