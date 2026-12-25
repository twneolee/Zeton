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

// 從裝置的 Untyped 一路對半切，切出蓋住 [lo, hi) 的 2 MB 頁框
bool cover(uint32_t slot, uint64_t at, unsigned bits, uint64_t lo, uint64_t hi, uint32_t& next, uint32_t& frames) {
    if (at >= hi || at + (1ull << bits) <= lo) return true;
    const Space s{0, slot, 0, 0};
    if (bits == 21) return frames < kFbFrames && make(s, Type::Frame, 21, kFb + frames++);
    if (next + 2 > kSplitEnd) return false;
    const uint32_t half = next;
    next += 2;
    if (call(slot, Method::Retype, Type::Untyped, bits - 1, kSelf, half, 2) != Status::Ok) return false;
    return cover(half, at, bits - 1, lo, hi, next, frames) && cover(half + 1, at + (1ull << (bits - 1)), bits - 1, lo, hi, next, frames);
}

// 寫一行。每秒 10 次，大多沒變：和上次一樣就不用再拆成字、逐格比
void put(uint32_t row, const char* s, Color color) {
    static uint64_t was[kRows];
    uint64_t h = 0xCBF29CE484222325ull ^ uint64_t(color);
    for (const char* p = s; *p; ++p) h = (h ^ uint8_t(*p)) * 0x100000001B3ull;
    if (row >= kRows || was[row] == h) return;
    was[row] = h;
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

// 現在列出哪一支：每支 3 秒，剛當掉的優先。沒啟動的不列
int choose() {
    static int shown = -1;
    static uint64_t since = 0;
    static uint32_t restarts[kMaxServices];
    int next = -1;
    auto listed = [&](int id) { return table().e[id].state != State::Off && g_states.chart(g_services[id].name); };
    for (int id = 0; id < g_count; ++id) {
        if (table().e[id].restarts == restarts[id]) continue;
        restarts[id] = table().e[id].restarts;
        if (listed(id)) next = id;
    }
    if (next < 0 && shown >= 0 && listed(shown) && now() - since < 3 * g_info->clock_hz) return shown;
    for (int i = 1; next < 0 && i <= g_count; ++i)
        if (const int id = (shown + i) % g_count; listed(id)) next = id;
    since = now();
    return shown = next;
}
// 一支服務所有的 state，縮排是包在哪一個裡面，> 是現在在的。放不下就以現在的 state 為中心
void draw_states(uint32_t row, uint32_t rows) {
    uint32_t at = 0;
    if (const int id = choose(); id >= 0) {
        const states::Chart* c = g_states.chart(g_services[id].name);
        char state[64], event[48], last[48];
        copy_status(id, state, event);
        copy_last(id, last);
        if (!alive(table().e[id])) state[0] = 0;
        uint32_t current = c->count;
        for (uint32_t i = 0; i < c->count; ++i) if (eq(g_states.state(c, i)->id, state)) current = i;
        const uint32_t n = rows - 1 < c->count ? rows - 1 : c->count;
        uint32_t first = current < c->count && current > n / 2 ? current - n / 2 : 0;
        if (first > c->count - n) first = c->count - n;
        Row t;
        t.s(g_services[id].name).s(": ").s(state[0] ? state : life_state(id)).s(", last event ").s(event[0] ? event : last[0] ? last : "-");
        if (n < c->count) t.s(" (states ").d(first + 1).s("-").d(first + n).s(" of ").d(c->count).s(")");
        t.put(row + at++, kText);
        uint32_t inside = current < c->count ? g_states.state(c, current)->depth : 0; // 包著它的那幾層也算在裡面
        bool parent[128] = {};
        for (uint32_t i = current; current < c->count && i-- > 0;)
            if (const uint32_t d = g_states.state(c, i)->depth; d < inside) { inside = d; if (i < 128) parent[i] = true; }
        for (uint32_t i = first; i < first + n; ++i) {
            const states::State* s = g_states.state(c, i);
            Row l;
            l.s(i == current ? "> " : "  ").pad(2 + 2 * (s->depth < 8 ? s->depth : 8)).s(s->id).pad(26).s(g_states.note(s));
            l.put(row + at++, i == current ? kGood : i < 128 && parent[i] ? kText : kDim);
        }
    }
    while (at < rows) put(row + at++, "", kText);
}
} // namespace

bool board_map() {
    for (uint32_t i = 0; i < kBoardPages; ++i)
        if (!map_copy(g_own, 0, kBoard + i, kBoardVa + i * kPage, R | W)) return false;
    return g_ready = true;
}

// 畫面的頁框第一次用到時才切，只切一次；接手的人直接用
bool board_open() {
    static bool done = false, ok = false;
    if (done) return ok;
    done = true;
    if (const FileInfo* f = states_file(); f && !g_states.open(file_data(f), f->size)) say("[z-init] services/states.tbl: damaged, no state list\n");
    const uint64_t lo = fb_low();
    const uint32_t frames = fb_frames();
    if (!frames) return false;
    if (table().takeovers == 0) {
        uint32_t next = kSplit, n = 0;
        for (uint32_t i = 0; i < g_info->untyped_count; ++i) {
            const auto& u = g_info->untyped[i];
            if (u.device && u.size_bits >= 21 && u.base <= g_info->fb_base && g_info->fb_base - u.base < 1ull << u.size_bits) cover(u.slot, u.base, u.size_bits, lo, g_info->fb_base + fb_bytes(), next, n);
        }
        if (n != frames) return false;
    }
    for (uint32_t i = 0; i < frames; ++i)
        if (!map_copy(g_own, 0, kFb + i, kFbVa + (uint64_t(i) << 21), R | W, 1)) return false;
    Page& p = board().page;
    p.cols = Screen::fit_cols(g_info->fb_width);
    p.rows = Screen::fit_rows(g_info->fb_height);
    p.magic = Page::kMagic;
    return ok = true;
}
void board_pen(bool mine) {
    if (!mine) return g_screen.close();
    g_screen.open(reinterpret_cast<volatile uint32_t*>(kFbVa + (g_info->fb_base - fb_low())), g_info->fb_width, g_info->fb_height, g_info->fb_stride, g_info->fb_format);
    g_screen.draw(board().page, g_states);
}
bool board_drawing() { return bool(g_screen); }
uint32_t board_changes() { return board().page.changes; }

bool board_give(int id, Space& sp) {
    if (!(g_services[id].need & kNeedScreen)) return true;
    uint32_t next = kScreenCopy;
    auto copy = [&](uint32_t frame, uint64_t va, uint8_t rights, uint64_t kind = 0) { return next < kScreenCopy + kScreenCopies && map_copy(sp, next++, frame, va, rights, kind); };
    svc::ScreenInfo info{};
    if (board_open()) {
        info = {fb_bytes(), g_info->fb_base - fb_low(), g_info->fb_width, g_info->fb_height, g_info->fb_stride, g_info->fb_format, 0};
        for (uint32_t i = 0; i < fb_frames(); ++i) if (!copy(kFb + i, svc::kFbVa + (uint64_t(i) << 21), R | W, 1)) return false;
        for (uint32_t i = 0; i < kBoardPages; ++i) if (!copy(kBoard + i, svc::kTextVa + i * kPage, R)) return false;
        if (const FileInfo* f = states_file(); f && f->pages <= kScreenCopies - kFbFrames - kBoardPages) {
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

void board_draw() {
    if (!board_open()) return draw_serial();
    Page& p = board().page;
    uint32_t row = 0;
    put(row++, "Zeton", kText);
    Row t;
    t.s("z-init #").d(uint64_t(g_me)).s(" primary, #").d(uint64_t(1 - g_me)).s(" standby, ").d(table().takeovers).s(" takeover(s)");
    t.put(row++, kDim);
    put(row++, "", kText);
    put(row++, "service         status      state                   events  restarts", kDim);
    // 放不下全部時（最少留 kLogLeast 行日誌），從後面收起好好的那幾支：有事的一定看得到
    const int fit = int(p.rows) - int(row) - int(kLogLeast) - 2;
    uint64_t hidden = 0;
    int hide = g_count > fit ? g_count - fit + 1 : 0; // 多收一支，留一行說收了幾支
    for (int id = g_count; id-- && hide;) if (table().e[id].state == State::Running || table().e[id].state == State::Off) { hidden |= bit(id); --hide; }
    for (int id = 0; id < g_count; ++id) {
        if (hidden >> id & 1) continue;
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
    if (hidden) {
        uint32_t n = 0;
        for (uint64_t h = hidden; h; h &= h - 1) ++n;
        Row l;
        l.s("+ ").d(n).s(" more, all running or off");
        l.put(row++, kDim);
    }
    put(row++, "", kText);

    // state 清單的高度固定（最多放得下最長的那一張），日誌才不會跟著上下跳；畫面小就少留幾行日誌
    uint32_t longest = 0;
    for (int id = 0; id < g_count; ++id) if (auto* c = g_states.chart(g_services[id].name); c && c->count > longest) longest = c->count;
    uint32_t logs = kLogShown, room = p.rows > row + logs + 1 ? p.rows - row - logs - 1 : 0;
    if (room < 8) { logs = kLogLeast; room = p.rows > row + logs + 1 ? p.rows - row - logs - 1 : 0; }
    if (room > longest + 1) room = longest + 1;
    if (longest && room >= 4) {
        draw_states(row, room);
        row += room;
        put(row++, "", kText);
    } else logs = kLogShown;
    Board& b = board();
    const uint32_t lines = b.lines;
    for (uint32_t i = lines > logs ? lines - logs : 0; i < lines; ++i) {
        char(&s)[kLineMax] = b.log[i % kLogRows];
        s[kCols] = 0;
        put(row++, s, kText);
    }
    while (row < p.rows) put(row++, "", kText);
    g_screen.draw(p, g_states); // 借出去的時候是關著的，什麼都不做
    screen_tick(p.changes);
}

} // namespace zeton::zi
