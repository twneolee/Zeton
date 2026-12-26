// Zeton z-init — 螢幕看板（設計 §10.4、階段二 §9.1）：每支服務一行；中間輪流列出一支服務所有的 state；最下面是最近幾行日誌
//
// 資料直接讀狀態頁，不打擾服務。這裡只決定「寫什麼」：字寫進共用的文字頁（libs/text），畫上去的程式 z-init 和 z-gfx 共用。
// 沒有畫面（或核心在用畫面收日誌）時，狀態改變就印一行到序列埠。
#include "init.h"
#include "../../libs/text/text.h"

namespace zeton::zi {

namespace {
using namespace text;
constexpr uint32_t kLogRows = 8, kLineMax = kCols + 1, kLogShown = kLogRows - 1, kLogLeast = 3;

struct Board {               // 兩隻 z-init 共用：換人接手，字和日誌都還在
    Page page;
    char log[kLogRows][kLineMax];
    volatile uint32_t lines, col;
};
static_assert(sizeof(Board) <= kPages * kPage && kPages == kBoardPages);
Board& board() { return *reinterpret_cast<Board*>(kBoardVa); }
Page& pane() { return *reinterpret_cast<Page*>(kPaneVa); } // 下半：有人用鍵盤下命令時才有
bool g_ready = false;        // 對映好了
Screen g_screen;             // 自己畫的時候才打開（screen.cpp 決定）
States g_states;
const FileInfo* states_file() { return find_file("services/states.tbl"); }
uint64_t fb_low() { return g_info->fb_base & ~0x1FFFFFull; }
uint64_t fb_bytes() { return uint64_t(g_info->fb_stride) * g_info->fb_height * 4; }
uint32_t fb_frames() { // 0 = 沒有畫面，或畫面不能用
    if (!g_info->fb_base || !g_info->fb_size || g_info->fb_format > 1) return 0;
    const uint32_t n = uint32_t((g_info->fb_base + fb_bytes() - fb_low() + 0x1FFFFF) >> 21);
    return n <= kFbFrames ? n : 0;
}

uint32_t fb_frame(uint32_t i) { // 第 i 格的頁框，第一次用到時才切；0 = 不行
    DeviceFrame f;
    return device_frame(fb_low() + (uint64_t(i) << 21), 21, f) && f.bits == 21 ? f.slot : 0;
}

// 寫一行。每秒 10 次，大多沒變：和上次一樣就不用再拆成字、逐格比
uint64_t g_was[kRows];
void put(uint32_t row, const char* s, Color color) {
    uint64_t h = 0xCBF29CE484222325ull ^ uint64_t(color);
    for (const char* p = s; *p; ++p) h = (h ^ uint8_t(*p)) * 0x100000001B3ull;
    if (row >= kRows || row >= board().page.rows || g_was[row] == h) return;
    g_was[row] = h;
    text::put(board().page, row, s, color);
}
struct Row : Line {
    void put(uint32_t row, Color c) { b[n] = 0; zi::put(row, b, c); }
};
bool alive(const Entry& e) { return e.state == State::Running || e.state == State::Held; }
void copy_last(int id, char (&out)[48]) {
    const volatile char* s = status_of(id).last;
    for (size_t i = 0; i < 48; ++i) { const char c = s[i]; out[i] = c >= ' ' && c < 127 ? c : 0; }
    out[47] = 0;
}

// 現在列出哪一支：每支 3 秒（一次放不下的，一段一段各 3 秒），剛當掉的優先。沒啟動的不列
// 在跑的那張圖有哪些 state 是它自己說的（狀態頁）：後來加的、換過圖的也看得到。還沒跑起來就看建置時的表。說明都從表裡找
struct StateList {
    struct One { char id[32]; uint32_t depth; const char* note; } one[128];
    uint32_t count = 0;
};
StateList g_list;
template <class F> uint32_t each_state(int id, F f) {
    const states::Chart* c = g_states.chart(g_services[id].name);
    const volatile char* names = status_of(id).names;
    constexpr uint32_t kEnd = sizeof status_of(id).names;
    uint32_t n = 0, i = 0;
    if (alive(table().e[id]))
        while (i < kEnd - 2 && names[i] && n < 128) { // 服務寫的：不成名稱的字換掉
            const uint32_t depth = uint8_t(names[i++]) - uint32_t('0');
            char s[32];
            uint32_t k = 0;
            for (; i < kEnd && names[i]; ++i) if (k < 31) { const char ch = names[i]; s[k++] = ch > ' ' && ch < 127 ? ch : '?'; }
            s[k] = 0;
            ++i;
            f(n++, s, depth < 9 ? depth : 0);
        }
    if (n || !c) return n;
    for (; n < c->count && n < 128; ++n) f(n, g_states.state(c, n)->id, g_states.state(c, n)->depth);
    return n;
}
// 每 0.1 秒都要用，所以記起來：重啟過、換過圖才重算
uint64_t version_of(int id) {
    const Entry& e = table().e[id];
    const volatile auto& s = status_of(id);
    return (uint64_t(e.generation) << 2 | uint64_t(alive(e)) << 1 | 1) * 0x9E3779B97F4A7C15ull ^ s.copy[0].sum;
}
uint32_t states_of(int id) {
    static struct { uint64_t version; uint32_t count; } known[kMaxServices];
    if (const uint64_t v = version_of(id); known[id].version != v) known[id] = {v, each_state(id, [](uint32_t, const char*, uint32_t) {})};
    return known[id].count;
}
void list_states(int id) {
    static uint64_t version = 0;
    static int whose = -1;
    const uint64_t v = version_of(id);
    if (whose == id && version == v) return;
    whose = id;
    version = v;
    const states::Chart* c = g_states.chart(g_services[id].name);
    g_list.count = each_state(id, [&](uint32_t i, const char* s, uint32_t depth) {
        auto& o = g_list.one[i];
        for (uint32_t k = 0; k < 32; ++k) { o.id[k] = s[k]; if (!s[k]) break; }
        o.id[31] = 0;
        o.depth = depth;
        o.note = "";
        if (c && i < c->count && eq(g_states.state(c, i)->id, s)) o.note = g_states.note(g_states.state(c, i));
        else for (uint32_t k = 0; c && k < c->count; ++k) if (eq(g_states.state(c, k)->id, s)) o.note = g_states.note(g_states.state(c, k));
    });
}
uint32_t parts(int id, uint32_t rows) { const uint32_t n = states_of(id); return n ? (n + rows - 1) / rows : 1; }
uint64_t g_since = 0; // 從什麼時候開始列這一支
int choose(uint32_t rows) {
    static int shown = -1;
    uint64_t& since = g_since;
    static uint32_t restarts[kMaxServices];
    int next = -1;
    auto listed = [&](int id) { return g_services[id].name[0] && table().e[id].state != State::Off && states_of(id); };
    for (int id = 0; id < g_count; ++id) {
        if (table().e[id].restarts == restarts[id]) continue;
        restarts[id] = table().e[id].restarts;
        if (listed(id)) next = id;
    }
    if (next < 0 && shown >= 0 && listed(shown) && now() - since < 3 * g_info->clock_hz * parts(shown, rows)) return shown;
    for (int i = 1; next < 0 && i <= g_count; ++i)
        if (const int id = (shown + i) % g_count; listed(id)) next = id;
    since = now();
    return shown = next;
}
// 一支服務所有的 state，縮排是包在哪一個裡面，> 是現在在的。放不下就先看現在的 state 那一段，再往下捲
void draw_states(uint32_t row, uint32_t rows) {
    uint32_t at = 0;
    if (const int id = choose(rows - 1); id >= 0) {
        list_states(id);
        const StateList* c = &g_list;
        char state[64], event[48], last[48];
        copy_status(id, state, event);
        copy_last(id, last);
        if (!alive(table().e[id])) state[0] = 0;
        uint32_t current = c->count;
        for (uint32_t i = 0; i < c->count; ++i) if (eq(c->one[i].id, state)) current = i;
        const uint32_t n = rows - 1 < c->count ? rows - 1 : c->count;
        static uint32_t begun = 0;
        static int whose = -1;
        if (whose != id || now() - g_since < g_info->clock_hz / 5) { whose = id; begun = current < c->count ? current / (n ? n : 1) : 0; } // 剛開始列：從現在的 state 那一段
        uint32_t first = uint32_t((begun + (now() - g_since) / (3 * g_info->clock_hz)) % parts(id, rows - 1)) * n;
        if (first > c->count - n) first = c->count - n;
        Row t;
        t.s(g_services[id].name).s(": ").s(state[0] ? state : life_state(id)).s(", last event ").s(event[0] ? event : last[0] ? last : "-");
        if (n < c->count) t.s(" (states ").d(first + 1).s("-").d(first + n).s(" of ").d(c->count).s(")");
        t.put(row + at++, kText);
        uint32_t inside = current < c->count ? c->one[current].depth : 0; // 包著它的那幾層也算在裡面
        bool parent[128] = {};
        for (uint32_t i = current; current < c->count && i-- > 0;)
            if (const uint32_t d = c->one[i].depth; d < inside) { inside = d; if (i < 128) parent[i] = true; }
        for (uint32_t i = first; i < first + n; ++i) {
            const auto* s = &c->one[i];
            Row l;
            l.s(i == current ? "> " : "  ").pad(2 + 2 * (s->depth < 8 ? s->depth : 8)).s(s->id).pad(26).s(s->note);
            l.put(row + at++, i == current ? kGood : i < 128 && parent[i] ? kText : kDim);
        }
    }
    while (at < rows) put(row + at++, "", kText);
}
} // namespace

bool board_map() {
    for (uint32_t i = 0; i < kBoardPages; ++i)
        if (!map_copy(g_own, 0, kBoard + i, kBoardVa + i * kPage, R | W) || !map_copy(g_own, 0, kPane + i, kPaneVa + i * kPage, R | W)) return false;
    return g_ready = true;
}

// 畫面的頁框第一次用到時才切，只切一次；接手的人直接用
bool board_open() {
    static bool done = false, ok = false;
    if (done) return ok;
    done = true;
    if (const FileInfo* f = states_file(); f && !g_states.open(file_data(f), f->size)) say("[z-init] services/states.tbl: damaged, no state list\n");
    const uint32_t frames = fb_frames();
    if (!frames) return false;
    for (uint32_t i = 0; i < frames; ++i)
        if (const uint32_t f = fb_frame(i); !f || !map_copy(g_own, 0, f, kFbVa + (uint64_t(i) << 21), R | W, 1)) return false;
    Page& p = board().page;
    if (p.magic == Page::kMagic) return ok = true; // 接手的：分成上下兩半的樣子照舊
    p.cols = Screen::fit_cols(g_info->fb_width);
    p.rows = Screen::fit_rows(g_info->fb_height);
    Page& low = pane();
    low.cols = p.cols;
    low.rows = p.rows - p.rows / 2; // 看板最多一半高
    low.magic = Page::kMagic;
    p.magic = Page::kMagic;
    return ok = true;
}
void board_pen(bool mine) {
    if (!mine) return g_screen.close();
    g_screen.open(reinterpret_cast<volatile uint32_t*>(kFbVa + (g_info->fb_base - fb_low())), g_info->fb_width, g_info->fb_height, g_info->fb_stride, g_info->fb_format);
    g_screen.draw(board().page, &pane(), g_states);
}
bool board_drawing() { return bool(g_screen); }
uint32_t board_changes() { return board().page.changes + pane().changes; }

bool board_give(int id, Space& sp) {
    if (g_services[id].need & kNeedPane) {
        if (!board_open()) return true; // 沒有畫面：Boot.pane = 0，它不會去看
        for (uint32_t i = 0; i < kPanePages; ++i) if (!map_copy(sp, base(id) + kRegionCopy + i, kPane + i, svc::kPaneVa + i * kPage, R | W)) return false;
    }
    if (!(g_services[id].need & kNeedScreen)) return true;
    uint32_t next = kScreenCopy;
    auto copy = [&](uint32_t frame, uint64_t va, uint8_t rights, uint64_t kind = 0) { return next < kScreenCopy + kScreenCopies && map_copy(sp, next++, frame, va, rights, kind); };
    svc::ScreenInfo info{};
    if (board_open()) {
        info = {fb_bytes(), g_info->fb_base - fb_low(), g_info->fb_width, g_info->fb_height, g_info->fb_stride, g_info->fb_format, 0};
        for (uint32_t i = 0; i < fb_frames(); ++i) if (const uint32_t f = fb_frame(i); !f || !copy(f, svc::kFbVa + (uint64_t(i) << 21), R | W, 1)) return false;
        for (uint32_t i = 0; i < kBoardPages; ++i) if (!copy(kBoard + i, svc::kTextVa + i * kPage, R) || !copy(kPane + i, svc::kPaneVa + i * kPage, R)) return false;
        for (uint32_t i = 0; i < kPicturePages; ++i) if (!copy(kPicture + i, svc::kPictureVa + i * kPage, R)) return false;
        if (const FileInfo* f = states_file(); f && f->pages <= kScreenCopies - kFbFrames - kBoardPages - kPanePages - kPicturePages) {
            info.states_size = f->size;
            for (uint32_t i = 0; i < f->pages; ++i) if (!copy(f->slot + i, svc::kStatesVa + i * kPage, R)) return false;
        }
    }
    return new_page(sp, svc::kScreenVa, R, reinterpret_cast<const uint8_t*>(&info), sizeof info);
}

void board_log(const char* s) {
    if (!g_ready) return;
    Board& b = board();
    for (; *s; ++s) {
        const uint32_t n = b.lines % kLogRows, c = b.col < kCols ? b.col : kCols;
        if (*s == '\n') { b.log[n][c] = 0; b.log[(n + 1) % kLogRows][0] = 0; b.lines = b.lines + 1; b.col = 0; }
        else if (c < kCols) { b.log[n][c] = *s; b.log[n][c + 1] = 0; b.col = c + 1; }
    }
}

// 沒有畫面：狀態改變就印一行
static void draw_serial() {
    static uint64_t shown[kMaxServices]; // 上次印的是哪個 state
    for (int id = 0; id < g_count; ++id) {
        if (!g_services[id].name[0]) continue; // 移除以後的空位
        const Entry& e = table().e[id];
        char state[64], event[48];
        copy_status(id, state, event);
        uint64_t h = uint64_t(e.state) * 1000003ull + uint64_t(reinterpret_cast<uintptr_t>(life_state(id)));
        for (const char* p = alive(e) ? state : ""; *p; ++p) h = h * 131 + uint8_t(*p);
        if (h != shown[id] && !g_quiet && table().phase >= 100) {
            Line l;
            l.s("[z-init] ").s(g_services[id].name).s(": ").s(life_state(id));
            if (alive(e)) l.s(", state ").s(state);
            l.end();
        }
        shown[id] = h;
    }
}

// 有人用鍵盤下命令：下半讓給他。那支不在了就收回來
static void share_screen() {
    Page& p = board().page;
    const uint32_t rows = Screen::fit_rows(g_info->fb_height);
    const int id = find_need(kNeedPane);
    const uint32_t lower = id >= 0 && alive(table().e[id]) && pane().lower == 1 ? rows / 2 : 0;
    if (p.lower == lower) return;
    p.rows = rows;
    if (lower) text::put(p, lower - 1, "", kDim); // 中間空一列
    p.rows = lower ? lower - 1 : rows;
    for (uint64_t& h : g_was) h = 0; // 全部重寫
    p.lower = lower;
    svc::fence();
    p.changes = p.changes + 1;
}
// 上面那張表一次放得下幾支。放不下就分頁，每頁 3 秒；有事的（沒在跑也不是沒啟動）每一頁都在最前面
static uint32_t pick(uint32_t fit, int (&show)[kMaxServices], uint32_t& page, uint32_t& pages) {
    int calm[kMaxServices];
    uint32_t n = 0, quiet = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int id = 0; id < g_count; ++id) {
            if (!g_services[id].name[0]) continue; // 移除以後的空位不列
            const State st = table().e[id].state;
            if ((st == State::Running || st == State::Off) != (pass == 1)) continue;
            if (!pass && n < fit) show[n++] = id;
            else if (pass) calm[quiet++] = id;
        }
    page = 0;
    pages = 1;
    if (n + quiet > fit) {
        const uint32_t room = fit > n ? fit - n : 0;
        if (!room) return n;
        pages = (quiet + room - 1) / room;
        page = uint32_t(now() / (3 * g_info->clock_hz) % pages);
        for (uint32_t i = page * room; i < quiet && i < (page + 1) * room; ++i) show[n++] = calm[i];
        return n;
    }
    n = 0; // 都放得下：照編號
    for (int id = 0; id < g_count; ++id) if (g_services[id].name[0]) show[n++] = id;
    return n;
}

void board_draw() {
    if (!board_open()) return draw_serial();
    share_screen();
    Page& p = board().page;
    uint32_t row = 1; // 第一列最後寫：要知道分幾頁
    Row t;
    t.s("z-init #").d(uint64_t(g_me)).s(" primary, #").d(uint64_t(1 - g_me)).s(" standby, ").d(table().takeovers).s(" takeover(s)");
    t.put(row++, kDim);
    put(row++, "", kText);
    // 最少留 kLogLeast 行日誌；整個畫面都是看板時再留 5 行給 state 清單
    const uint32_t keep = row + 1 + 1 + kLogLeast + (p.lower ? 0 : 1 + 5), fit = p.rows > keep + 3 ? p.rows - keep : 3;
    int show[kMaxServices];
    uint32_t page, pages;
    const uint32_t n = pick(fit, show, page, pages);
    Row title;
    title.s("Zeton");
    if (pages > 1) title.s("  (page ").d(page + 1).s("/").d(pages).s(")");
    title.put(0, kText);
    put(row++, "service         status      state                   events  restarts", kDim);
    for (uint32_t k = 0; k < n; ++k) {
        const int id = show[k];
        const Entry& e = table().e[id];
        char state[64], event[48];
        copy_status(id, state, event);
        Row l;
        state[23] = 0; // 每欄固定寬度，共 68 個字：640 寬的畫面放得下 69 個
        l.s(g_services[id].name).pad(16).s(life_state(id)).pad(28); // life_state：它那份 z-service 圖目前的 state
        l.s(alive(e) ? state : "-").pad(52).d(status_of(id).events);
        l.pad(60).d(e.restarts);
        l.put(row++, alive(e) ? kGood : e.state == State::Off ? kDim : e.state == State::Starting ? kWarn : kBad);
    }
    for (uint32_t k = n; pages > 1 && k < fit; ++k) put(row++, "", kText); // 最後一頁比較短：下面的不要跟著跳
    put(row++, "", kText);

    // state 清單的高度固定（最多放得下最長的那一張），日誌才不會跟著上下跳；畫面小就少留幾行日誌
    uint32_t longest = 0;
    for (int id = 0; id < g_count; ++id) { if (!g_services[id].name[0]) continue; if (const uint32_t c = states_of(id); c > longest) longest = c; }
    uint32_t logs = kLogShown, room = p.rows > row + logs + 1 ? p.rows - row - logs - 1 : 0;
    if (room < 8) { logs = kLogLeast; room = p.rows > row + logs + 1 ? p.rows - row - logs - 1 : 0; }
    if (room > longest + 1) room = longest + 1;
    if (longest && room >= 4) {
        draw_states(row, room);
        row += room;
        put(row++, "", kText);
    } else logs = p.rows > row + kLogShown ? kLogShown : p.rows > row ? p.rows - row : 0;
    Board& b = board();
    const uint32_t lines = b.lines;
    for (uint32_t i = lines > logs ? lines - logs : 0; i < lines; ++i) {
        char(&s)[kLineMax] = b.log[i % kLogRows];
        s[kCols] = 0;
        put(row++, s, kText);
    }
    while (row < p.rows) put(row++, "", kText);
    g_screen.draw(p, &pane(), g_states); // 借出去的時候是關著的，什麼都不做
    screen_tick(board_changes());
}

} // namespace zeton::zi
