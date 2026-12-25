// Zeton UEFI Loader — 圖形開機畫面（GOP framebuffer）
//
//   ┌──────────────────────────────────────────────┐
//   │                  ◯  ← 無極：一個空的圓          │
//   │                 (☯) ← 太極：從無極生出          │
//   │                 無極                          │
//   │       ZETON · AI-CORE MICROKERNEL OS          │
//   │      ●───●───●───◉───○───○───○   ← loader.scxml 的每個 state
//   │               load_kernel                    │
//   │        kernel.elf 1.2 MiB -> 0x00200000       │
//   │ [log] ...                     Zeton UEFI Loader│
//   └──────────────────────────────────────────────┘
//
// 全部用整數運算（RISC-V 版不用浮點），圖示邊緣用 4×4 超取樣反鋸齒。
#include "loader.h"
#include "font.h"
#include "icon.h"

namespace uefi::splash {

namespace {

Framebuffer g{};
bool g_on = false;
uint32_t W = 0, H = 0, S = 1;      // S：文字放大倍率

// 版面（draw() 計算）
constexpr int kMaxNodes = 24;
int g_nodes = 0;
Node g_node[kMaxNodes];
uint32_t g_pipe_y = 0, g_pipe_x0 = 0, g_pipe_step = 0;
uint32_t g_name_y = 0, g_status_y = 0, g_log_y = 0, g_log_rows = 0;
const char* g_footer = "";

constexpr int kLogRows = 6;
constexpr int kLogCols = 120;
char g_log[kLogRows][kLogCols + 1];
int g_log_count = 0;

constexpr uint32_t kBgTop = 0x05080F, kBgBottom = 0x0D1829;
using uefi::icon::kLight, uefi::icon::kDark;
constexpr uint32_t kText = 0xE9F2FF, kDim = 0x6F88A3, kLogText = 0x4F6884, kDone = 0x39B4FF, kPending = 0x2A3F57,
                   kFail = 0xFF5A5A;

// ---- 像素 ----
inline uint32_t encode(uint32_t rgb) {
    if (g.format == PixelFormat::BGRX8) return rgb & 0xFFFFFF;
    return ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);
}
inline uint32_t decode(uint32_t px) { return encode(px); } // 交換 R、B 兩次就回來

inline volatile uint32_t* at(uint32_t x, uint32_t y) {
    return reinterpret_cast<volatile uint32_t*>(g.base) + uint64_t(y) * g.pixels_per_line + x;
}
inline void put(uint32_t x, uint32_t y, uint32_t rgb) {
    if (x < W && y < H) *at(x, y) = encode(rgb);
}
inline uint32_t get(uint32_t x, uint32_t y) { return decode(*at(x, y)); }

using uefi::icon::mix;
inline void blend(uint32_t x, uint32_t y, uint32_t rgb, uint32_t alpha /*0..255*/) {
    if (x >= W || y >= H || alpha == 0) return;
    put(x, y, alpha >= 255 ? rgb : mix(get(x, y), rgb, alpha + (alpha >> 7)));
}

inline uint32_t bg(uint32_t y) { return mix(kBgTop, kBgBottom, H > 1 ? y * 256 / (H - 1) : 0); }

void fill_bg(uint32_t y0, uint32_t y1) {
    for (uint32_t y = y0; y < y1 && y < H; ++y) {
        uint32_t px = encode(bg(y));
        volatile uint32_t* row = at(0, y);
        for (uint32_t x = 0; x < W; ++x) row[x] = px;
    }
}

void fill_rect(int x, int y, int w, int h, uint32_t rgb) {
    for (int j = y; j < y + h; ++j)
        for (int i = x; i < x + w; ++i)
            if (i >= 0 && j >= 0) put(uint32_t(i), uint32_t(j), rgb);
}

// ---- 文字 ----
uint32_t text_w(const char* s, uint32_t scale, uint32_t spacing = 0) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n ? n * (font::kCellW * scale + spacing) - spacing : 0;
}

void glyph(int x, int y, char ch, uint32_t rgb, uint32_t scale) {
    if (ch < 0x20 || ch > 0x7E) ch = '?';
    const uint8_t* a = font::kAscii + (ch - 0x20) * font::kCellW * font::kCellH;
    for (int gy = 0; gy < font::kCellH; ++gy)
        for (int gx = 0; gx < font::kCellW; ++gx) {
            uint8_t v = a[gy * font::kCellW + gx];
            if (!v) continue;
            for (uint32_t sy = 0; sy < scale; ++sy)
                for (uint32_t sx = 0; sx < scale; ++sx)
                    blend(uint32_t(x + gx * int(scale) + int(sx)), uint32_t(y + gy * int(scale) + int(sy)), rgb, v);
        }
}

void text(int x, int y, const char* s, uint32_t rgb, uint32_t scale, uint32_t spacing = 0, uint32_t max_w = ~0u) {
    uint32_t used = 0, adv = font::kCellW * scale;
    for (; *s; ++s) {
        if (used + adv > max_w) break;
        glyph(x + int(used), y, *s, rgb, scale);
        used += adv + spacing;
    }
}

void text_centered(uint32_t y, const char* s, uint32_t rgb, uint32_t scale, uint32_t spacing = 0) {
    uint32_t w = text_w(s, scale, spacing);
    if (w > W) w = W;
    text(int(W - w) / 2, int(y), s, rgb, scale, spacing, W);
}

// 「無極」：大螢幕原尺寸，小螢幕 2×2 平均縮成一半
uint32_t title(uint32_t top) {
    bool half = H < 600;
    uint32_t tw = half ? font::kTitleW / 2 : font::kTitleW, th = half ? font::kTitleH / 2 : font::kTitleH;
    uint32_t x0 = (W - tw) / 2;
    for (uint32_t y = 0; y < th; ++y)
        for (uint32_t x = 0; x < tw; ++x) {
            uint32_t a;
            if (half) {
                const uint8_t* p = font::kTitle + (2 * y) * font::kTitleW + 2 * x;
                a = (p[0] + p[1] + p[font::kTitleW] + p[font::kTitleW + 1]) >> 2;
            } else {
                a = font::kTitle[y * font::kTitleW + x];
            }
            blend(x0 + x, top + y, kLight, a);
        }
    return th;
}

void icon(uint32_t cx, uint32_t cy, uint32_t r) { // 太極半徑 r；形狀在 icon.h，kernel 的日誌畫面也用它
    uefi::icon::draw(int32_t(cx), int32_t(cy), r, S, [](int32_t y) { return bg(uint32_t(y)); },
                       [](int32_t x, int32_t y, uint32_t rgb) { if (x >= 0 && y >= 0) put(uint32_t(x), uint32_t(y), rgb); });
}

// ---- 流程列 ----
void disc(int cx, int cy, int r, uint32_t rgb, bool filled) {
    int64_t r8 = int64_t(r) * 8, in8 = filled ? -1 : (int64_t(r) - int64_t(S) * 2) * 8;
    for (int py = -r - 1; py <= r + 1; ++py)
        for (int px = -r - 1; px <= r + 1; ++px) {
            uint32_t hits = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    int64_t X = int64_t(px) * 8 - 3 + sx * 2, Y = int64_t(py) * 8 - 3 + sy * 2, d2 = X * X + Y * Y;
                    if (d2 <= r8 * r8 && (in8 < 0 || d2 >= in8 * in8)) ++hits;
                }
            if (hits) blend(uint32_t(cx + px), uint32_t(cy + py), rgb, hits * 255 / 16);
        }
}

uint32_t node_x(int i) { return g_pipe_x0 + uint32_t(i) * g_pipe_step; }

void clear_band(uint32_t y, uint32_t h) { fill_bg(y, y + h); }

void redraw_log() {
    if (!g_log_rows) return;
    uint32_t lh = font::kCellH * S;
    clear_band(g_log_y, g_log_rows * lh);
    uint32_t max_w = W - 16 * S - text_w(g_footer, S) - 24 * S;
    int first = g_log_count > int(g_log_rows) ? g_log_count - int(g_log_rows) : 0;
    for (int i = first; i < g_log_count; ++i)
        text(int(12 * S), int(g_log_y + uint32_t(i - first) * lh), g_log[i % kLogRows], kLogText, S, 0, max_w);
    uint32_t fy = g_log_y + (g_log_rows - 1) * lh;
    text(int(W - 12 * S - text_w(g_footer, S)), int(fy), g_footer, kDim, S);
}

} // namespace

bool init(const Framebuffer& fb) {
    g = fb;
    g_on = fb.base && fb.width >= 320 && fb.height >= 240 &&
           (fb.format == PixelFormat::RGBX8 || fb.format == PixelFormat::BGRX8);
    if (!g_on) return false;
    W = fb.width;
    H = fb.height;
    S = H >= 900 ? 2 : 1;
    g_log_count = 0;
    return true;
}

bool active() { return g_on; }
void off() { g_on = false; }

void draw(int node_count, const char* footer) {
    if (!g_on) return;
    g_nodes = node_count;
    g_footer = footer;
    fill_bg(0, H);

    uint32_t r = H / 7 < W / 9 ? H / 7 : W / 9;
    uint32_t cy = H * 30 / 100;
    icon(W / 2, cy, r);

    uint32_t y = cy + r * 29 / 20 + H / 40;
    y += title(y) + 8 * S;
    text_centered(y, "ZETON - AI-CORE MICROKERNEL OS", kDim, S, 2 * S);
    y += font::kCellH * S;

    // 流程列：每個 state 一個節點
    g_pipe_y = y + (H - y) / 7 + 8 * S;
    uint32_t span = W * 6 / 10;
    if (g_nodes > 1 && span > uint32_t(g_nodes - 1) * 110 * S) span = uint32_t(g_nodes - 1) * 110 * S;
    g_pipe_step = g_nodes > 1 ? span / uint32_t(g_nodes - 1) : 0;
    g_pipe_x0 = (W - span) / 2;
    for (int i = 0; i < kMaxNodes; ++i) g_node[i] = Node::Pending;
    node(0, Node::Pending, "");

    g_name_y = g_pipe_y + 16 * S;
    g_status_y = g_name_y + (font::kCellH + 4) * S;
    uint32_t lh = font::kCellH * S, log_top_min = g_status_y + lh + 10 * S, bottom = H - 8 * S;
    g_log_rows = bottom > log_top_min ? (bottom - log_top_min) / lh : 0;
    if (g_log_rows > kLogRows) g_log_rows = kLogRows;
    g_log_y = bottom - g_log_rows * lh;
    if (g_log_rows == 0) g_log_y = bottom;
    redraw_log();
}

void node(int i, Node st, const char* name) {
    if (!g_on || i < 0 || i >= g_nodes || i >= kMaxNodes) return;
    g_node[i] = st;
    // 整列重畫：連線（到達的那一段亮起來）→ 節點
    int r = int(9 * S);
    fill_bg(g_pipe_y - uint32_t(r) - 2, g_pipe_y + uint32_t(r) + 3);
    for (int k = 0; k + 1 < g_nodes; ++k)
        fill_rect(int(node_x(k)), int(g_pipe_y - S), int(g_pipe_step), int(2 * S), g_node[k + 1] == Node::Pending ? kPending : kDone);
    for (int k = 0; k < g_nodes; ++k) {
        int x = int(node_x(k)), y = int(g_pipe_y);
        fill_rect(x - int(7 * S), y - int(7 * S), int(14 * S) + 1, int(14 * S) + 1, bg(uint32_t(y)));
        switch (g_node[k]) {
        case Node::Pending: disc(x, y, int(6 * S), kPending, false); break;
        case Node::Done: disc(x, y, int(6 * S), kDone, true); break;
        case Node::Active:
            disc(x, y, int(9 * S), kText, false);
            disc(x, y, int(4 * S), kText, true);
            break;
        case Node::Failed: disc(x, y, int(7 * S), kFail, true); break;
        }
    }
    if (st == Node::Active || st == Node::Failed) {
        clear_band(g_name_y, font::kCellH * S);
        text_centered(g_name_y, name, st == Node::Failed ? kFail : kText, S, S);
    }
}

void status(const char* s, uint32_t rgb) {
    if (!g_on) return;
    clear_band(g_status_y, font::kCellH * S);
    text_centered(g_status_y, s, rgb, S);
}

void log_line(const char* s) {
    if (!g_on) return;
    char* d = g_log[g_log_count % kLogRows];
    int n = 0;
    for (; s[n] && n < kLogCols; ++n) d[n] = s[n];
    d[n] = 0;
    ++g_log_count;
    redraw_log();
}

void fail(const char* message) {
    if (!g_on) return;
    clear_band(g_name_y, font::kCellH * S);
    text_centered(g_name_y, "BOOT FAILED", kFail, S, 2 * S);
    status(message, 0xFFB0B0);
}

void note(int row, const char* s) {
    if (!W) return;
    const uint32_t lh = (font::kCellH + 2) * S, y = 4 * S + uint32_t(row) * lh;
    fill_rect(0, int(y), int(W), int(lh), 0);
    text(int(8 * S), int(y), s, 0xFFFFFF, S, 0, W - 16 * S);
}

void menu(const char* const* items, int count, int sel, const char* hint) {
    if (!g_on) return;
    // 第一次畫選單：日誌區縮成 2 行（小螢幕 1 行），騰出空間；選單從流程列的位置開始（開機管理程式沒有流程列）
    uint32_t lh = font::kCellH * S, keep = H < 600 ? 1 : 2;
    if (g_log_rows > keep) {
        clear_band(g_log_y, g_log_rows * lh);
        g_log_y += (g_log_rows - keep) * lh;
        g_log_rows = keep;
        redraw_log();
    }
    uint32_t row = (font::kCellH + 10) * S;
    uint32_t top = g_pipe_y > 16 * S ? g_pipe_y - 16 * S : g_pipe_y, bottom = g_log_y > 8 * S ? g_log_y - 8 * S : g_log_y;
    clear_band(top, bottom > top ? bottom - top : row);
    uint32_t w = 460 * S;
    if (w > W - 40) w = W - 40;
    uint32_t x0 = (W - w) / 2;
    int fit = int((bottom - top) / row) - 1;
    if (fit < 1) fit = 1;
    int first = sel >= fit ? sel - fit + 1 : 0;
    for (int i = first; i < count && i < first + fit; ++i) {
        uint32_t y = top + uint32_t(i - first) * row;
        bool on = i == sel;
        if (on) fill_rect(int(x0), int(y), int(w), int(row - 2 * S), kDone);
        char num[4] = {char('1' + (i < 9 ? i : 8)), '.', ' ', 0};
        text(int(x0 + 12 * S), int(y + 5 * S), num, on ? kDark : kDim, S);
        text(int(x0 + 12 * S + text_w(num, S)), int(y + 5 * S), items[i], on ? kDark : kText, S, 0, w - 40 * S);
    }
    int shown = count - first < fit ? count - first : fit;
    text_centered(top + uint32_t(shown) * row + 4 * S, hint, kDim, S);
}

} // namespace uefi::splash
