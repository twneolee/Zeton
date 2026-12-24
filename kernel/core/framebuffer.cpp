#include <zeton/framebuffer.h>
#include "../../boot/uefi/font.h" // 和 loader 用同一套點陣字
#include "../../boot/uefi/icon.h" // 和同一個圖示

namespace zeton::fb {

namespace {
Framebuffer g{};
bool g_ok = false;

inline uint32_t encode(uint32_t rgb) {
    uint8_t r = (rgb >> 16) & 0xFF, gg = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    return g.format == PixelFormat::RGBX8 ? (uint32_t(b) << 16) | (uint32_t(gg) << 8) | r : rgb; // BGRX = 0x00RRGGBB
}
} // namespace

void init(const Framebuffer& fb) {
    g = fb;
    g_ok = fb.base != 0 && fb.width != 0 && fb.format != PixelFormat::Other;
}

bool available() { return g_ok; }

void fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb) {
    if (!g_ok) return;
    uint32_t px = encode(rgb);
    auto* base = reinterpret_cast<volatile uint32_t*>(g.base);
    for (uint32_t j = y; j < y + h && j < g.height; ++j)
        for (uint32_t i = x; i < x + w && i < g.width; ++i) base[uint64_t(j) * g.pixels_per_line + i] = px;
}

void clear(uint32_t rgb) { fill_rect(0, 0, g.width, g.height, rgb); }

// 簡單的開機畫面：深色背景 + 中央 "核心環"（J.A.R.V.I.S 風格的方形示意）
void draw_boot_splash() {
    if (!g_ok) return;
    clear(0x0A0F1A);
    uint32_t cx = g.width / 2, cy = g.height / 2;
    uint32_t s = (g.height < g.width ? g.height : g.width) / 6;
    fill_rect(cx - s, cy - s, 2 * s, 2 * s, 0x00B4FF);         // 外框
    fill_rect(cx - s + 6, cy - s + 6, 2 * s - 12, 2 * s - 12, 0x0A0F1A);
    fill_rect(cx - s / 3, cy - s / 3, 2 * s / 3, 2 * s / 3, 0x66E0FF); // 核心
    fill_rect(cx - s, cy + s + 20, 2 * s, 4, 0x1E3A5F);       // 進度條底
}

namespace {
namespace font = loader::font;
constexpr uint32_t kMaxCols = 256, kMaxRows = 128, kMargin = 4;
char g_cell[kMaxRows][kMaxCols]; // 畫面上現在的字：捲動時只重畫有變的，不去讀 framebuffer（很慢）
uint32_t g_cols = 0, g_rows = 0, g_cx = 0, g_cy = 0, g_scale = 1;
uint32_t g_top = 0; // 文字從這裡開始；上面是圖示，不跟著捲動

void draw_cell(uint32_t col, uint32_t row, char ch) {
    if (g_cell[row][col] == ch) return;
    g_cell[row][col] = ch;
    auto* base = reinterpret_cast<volatile uint32_t*>(g.base);
    const uint8_t* a = &font::kAscii[(ch - 0x20) * font::kCellW * font::kCellH];
    const uint32_t x0 = kMargin + col * font::kCellW * g_scale, y0 = g_top + kMargin + row * font::kCellH * g_scale;
    for (uint32_t y = 0; y < font::kCellH * g_scale; ++y)
        for (uint32_t x = 0; x < font::kCellW * g_scale; ++x) {
            uint32_t v = a[y / g_scale * font::kCellW + x / g_scale] * 0xE0u / 255;
            base[uint64_t(y0 + y) * g.pixels_per_line + x0 + x] = v << 16 | v << 8 | v;
        }
}
void new_line() {
    g_cx = 0;
    if (++g_cy < g_rows) return;
    const uint32_t half = g_rows / 2;
    for (uint32_t r = 0; r < g_rows; ++r)
        for (uint32_t c = 0; c < g_cols; ++c) draw_cell(c, r, r + half < g_rows ? g_cell[r + half][c] : ' ');
    g_cy = g_rows - half;
}
} // namespace

bool text_start() {
    if (!g_ok) return false;
    g_scale = g.width >= 2560 ? 2 : 1;
    g_cols = (g.width - 2 * kMargin) / (font::kCellW * g_scale);
    const uint32_t r = g.height / 24, half = loader::icon::extent(r, g_scale); // 整個圖示約是畫面高的八分之一
    g_top = g.height >= 400 && g.width >= 400 ? 2 * half + kMargin : 0;       // 畫面太小就不放，留給字
    g_rows = (g.height - g_top - 2 * kMargin) / (font::kCellH * g_scale);
    if (g_cols > kMaxCols) g_cols = kMaxCols;
    if (g_rows > kMaxRows) g_rows = kMaxRows;
    if (g_cols < 20 || g_rows < 4) return false;
    clear(0);
    if (g_top) loader::icon::draw(int32_t(g.width / 2), int32_t(half + kMargin / 2), r, g_scale, [](int32_t) { return 0u; },
        [](int32_t x, int32_t y, uint32_t rgb) {
            if (x >= 0 && y >= 0 && uint32_t(x) < g.width && uint32_t(y) < g.height) reinterpret_cast<volatile uint32_t*>(g.base)[uint64_t(y) * g.pixels_per_line + uint32_t(x)] = encode(rgb);
        });
    for (auto& row : g_cell)
        for (char& c : row) c = ' ';
    g_cx = g_cy = 0;
    return true;
}

bool text_size(uint32_t& cols, uint32_t& rows) { cols = g_cols; rows = g_rows; return g_cols; }
void text_at(uint32_t col, uint32_t row, char c) {
    if (col < g_cols && row < g_rows) draw_cell(col, row, c >= 0x20 && c < 0x7F ? c : ' ');
}

void text_putc(char c) {
    if (c == '\n') return new_line();
    if (c == '\r') { g_cx = 0; return; }
    if (g_cx == g_cols) new_line();
    draw_cell(g_cx++, g_cy, c >= 0x20 && c < 0x7F ? c : '?');
}

} // namespace zeton::fb
