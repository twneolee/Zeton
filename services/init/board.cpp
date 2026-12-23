// Zeton z-init — 螢幕看板（設計 §10.4）：每支服務一行，最下面是最近幾行日誌。資料直接讀狀態頁，不打擾服務
// 沒有畫面（或核心在用畫面收日誌）時，狀態改變就印一行到序列埠。階段二有了 z-gfx，這裡就變成它的用戶端。
#include "init.h"
#include "../../boot/uefi/font.h"

namespace zeton::zi {

namespace {
using loader::font::kCellW, loader::font::kCellH;
constexpr int kCols = 100, kLogRows = 8, kRows = 4 + kMaxServices + 2 + kLogRows;
constexpr uint32_t kBg = 0x101418, kText = 0xC8D0D8, kDim = 0x788088, kGood = 0x7FD48A, kWarn = 0xFFD27F, kBad = 0xFF8080;

volatile uint32_t* g_fb = nullptr;
uint32_t g_cols = 0, g_rows = 0;
char g_shown[kRows][kCols + 1];
uint32_t g_color[kRows];
char g_log[kLogRows][kCols + 1];
uint32_t g_lines = 0, g_col = 0;

void draw_row(uint32_t row, const char* s, uint32_t color) {
    if (row >= g_rows) return;
    char(&old)[kCols + 1] = g_shown[row];
    const bool recolor = g_color[row] != color;
    bool ended = false;
    for (uint32_t c = 0; c < g_cols; ++c) {
        if (!s[c]) ended = true;
        const char ch = ended ? ' ' : s[c];
        if (old[c] == ch && !(recolor && ch != ' ')) continue; // 只重畫有變的字
        old[c] = ch;
        const uint8_t* a = &loader::font::kAscii[(ch >= ' ' && ch < 127 ? ch - ' ' : 0) * kCellW * kCellH];
        for (int y = 0; y < kCellH; ++y) {
            volatile uint32_t* p = g_fb + (8 + row * uint32_t(kCellH) + uint32_t(y)) * g_info->fb_stride + 8 + c * uint32_t(kCellW);
            for (int x = 0; x < kCellW; ++x) {
                const uint32_t v = *a++;
                uint32_t rgb = 0;
                for (int sh = 0; sh < 24; sh += 8) rgb |= (((kBg >> sh & 255) * (255 - v) + (color >> sh & 255) * v) / 255) << sh;
                p[x] = g_info->fb_format == 1 ? rgb : (rgb & 0xFF00) | rgb >> 16 | (rgb & 0xFF) << 16;
            }
        }
    }
    g_color[row] = color;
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
} // namespace

void board_init() {
    if (!g_info->fb_base || !g_info->fb_size || g_info->fb_format > 1) return;
    const uint64_t lo = g_info->fb_base & ~0x1FFFFFull, bytes = uint64_t(g_info->fb_stride) * g_info->fb_height * 4, hi = g_info->fb_base + bytes;
    const uint32_t frames = uint32_t((hi - lo + 0x1FFFFF) >> 21);
    if (frames > kFbFrames) return;
    if (table().takeovers == 0) { // 頁框只切一次，接手的人直接用
        uint32_t next = kSplit, n = 0;
        for (uint32_t i = 0; i < g_info->untyped_count; ++i) {
            const auto& u = g_info->untyped[i];
            if (u.device && u.size_bits >= 21 && u.base <= g_info->fb_base && g_info->fb_base - u.base < 1ull << u.size_bits) cover(u.slot, u.base, u.size_bits, lo, hi, next, n);
        }
        if (n != frames) return;
    }
    for (uint32_t i = 0; i < frames; ++i)
        if (!map_copy(g_own, 0, kFb + i, kFbVa + (uint64_t(i) << 21), R | W, 1)) return;
    g_fb = reinterpret_cast<volatile uint32_t*>(kFbVa + (g_info->fb_base - lo));
    g_cols = (g_info->fb_width - 16) / uint32_t(kCellW);
    if (g_cols > uint32_t(kCols)) g_cols = kCols;
    g_rows = (g_info->fb_height - 16) / uint32_t(kCellH);
    if (g_rows > uint32_t(kRows)) g_rows = kRows;
    for (uint64_t i = 0; i < bytes / 4; ++i) const_cast<uint32_t*>(g_fb)[i] = kBg;
    for (auto& r : g_shown) for (char& c : r) c = ' ';
    board_draw(true);
}

void board_log(const char* s) {
    for (; *s; ++s) {
        char(&row)[kCols + 1] = g_log[g_lines % kLogRows];
        if (*s == '\n') { row[g_col] = 0; ++g_lines; g_col = 0; g_log[g_lines % kLogRows][0] = 0; }
        else if (g_col < uint32_t(kCols)) { row[g_col++] = *s; row[g_col] = 0; }
    }
}

void board_draw(bool all) {
    (void)all;
    static uint64_t shown[kMaxServices]; // 沒有畫面時：上次印的是哪個 state
    uint32_t row = 0;
    if (g_fb) {
        draw_row(row++, "Zeton", kText);
        Line t;
        t.s("z-init #").d(uint64_t(g_me)).s(" primary, #").d(uint64_t(1 - g_me)).s(" standby, ").d(table().takeovers).s(" takeover(s)");
        t.b[t.n] = 0;
        draw_row(row++, t.b, kDim);
        ++row;
        draw_row(row++, "service         status      state                   events  restarts", kDim);
    }
    for (int id = 0; id < g_count; ++id) {
        const Entry& e = table().e[id];
        char state[64], event[48];
        copy_status(id, state, event);
        const uint32_t st = uint32_t(e.state) < 7 ? uint32_t(e.state) : 0;
        const bool alive = e.state == State::Running || e.state == State::Held;
        if (!g_fb) {
            uint64_t h = st * 1000003ull + uint64_t(reinterpret_cast<uintptr_t>(life_state(id)));
            for (const char* p = alive ? state : ""; *p; ++p) h = h * 131 + uint8_t(*p);
            if (h != shown[id] && !g_quiet && table().phase >= 100) {
                Line l;
                l.s("[z-init] ").s(g_services[id].name).s(": ").s(life_state(id));
                if (alive) l.s(", state ").s(state);
                l.end();
            }
            shown[id] = h;
            continue;
        }
        Line l;
        auto pad = [&](size_t col) { while (l.n < col) l.b[l.n++] = ' '; };
        state[23] = 0; // 每欄固定寬度，共 68 個字：640 寬的畫面放得下 69 個
        l.s(g_services[id].name); pad(16);
        l.s(life_state(id)); pad(28); // 它那份 z-service 圖目前的 state
        l.s(alive ? state : "-"); pad(52);
        l.d(status_of(id).events); pad(60);
        l.d(e.restarts);
        l.b[l.n] = 0;
        draw_row(row++, l.b, alive ? kGood : e.state == State::Off ? kDim : e.state == State::Starting ? kWarn : kBad);
    }
    if (!g_fb) return;
    ++row;
    for (uint32_t i = g_lines > kLogRows - 1 ? g_lines - (kLogRows - 1) : 0; i < g_lines; ++i) draw_row(row++, g_log[i % kLogRows], kText);
}

} // namespace zeton::zi
