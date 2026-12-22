#include <zeton/framebuffer.h>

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

} // namespace zeton::fb
