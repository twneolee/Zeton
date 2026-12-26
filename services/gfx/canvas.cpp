#include "canvas.h"

using namespace zeton;

namespace {
constexpr uint32_t kRgb[uint32_t(picture::Color::kCount)] = {0x101418, 0x1C242C, 0x5C6870, 0x889098, 0xC8D0D8, 0x7FD48A, 0x1E3A28, 0xFFD27F}; // Back、Panel、Line、Dim、Text、Good、GoodPanel、Warn
uint32_t mix(uint32_t a, uint32_t b, uint32_t v) { // v = 255 全是 b
    uint32_t out = 0;
    for (int sh = 0; sh < 24; sh += 8) out |= (((a >> sh & 255) * (255 - v) + (b >> sh & 255) * v) / 255) << sh;
    return out;
}
void tail_of(const text::Page& from, text::Page& to) { // 最後有字的 4 行（正在打的在最下面）
    const uint32_t rows = from.rows < text::kRows ? from.rows : text::kRows, cols = from.cols < text::kCols ? from.cols : text::kCols;
    uint32_t end = rows;
    auto blank = [&](uint32_t r) { for (uint32_t c = 0; c < cols; ++c) if (from.cell[r][c] > ' ') return false; return true; };
    if (from.magic != text::Page::kMagic || from.lower != 1) end = 0;
    while (end && blank(end - 1)) --end;
    const uint32_t first = end > text::kPictureRows ? end - text::kPictureRows : 0;
    for (uint32_t r = 0; r < text::kPictureRows; ++r) {
        const bool some = first + r < end;
        to.color[r] = some ? from.color[first + r] : uint8_t(text::kText);
        for (uint32_t c = 0; c < text::kCols; ++c) to.cell[r][c] = some && c < cols ? from.cell[first + r][c] : uint16_t(' ');
    }
    to.magic = text::Page::kMagic;
    to.changes = from.changes;
}
} // namespace

bool canvas::take() {
    const auto* side = reinterpret_cast<const picture::Side*>(svc::kPictureVa);
    if (side[0].head.on != 1) { have = false; return false; }
    const uint32_t t = side[0].head.turn;
    if (have && t == seen) return true;
    svc::fence();
    const picture::Side& from = side[t & 1];
    const uint32_t n = from.head.count < picture::kItems ? from.head.count : picture::kItems;
    for (uint32_t i = 0; i < n * (sizeof(picture::Item) / 8); ++i) reinterpret_cast<uint64_t*>(item)[i] = reinterpret_cast<const volatile uint64_t*>(from.item)[i];
    svc::fence();
    count = n;
    changed = have = true;
    seen = side[0].head.turn == t ? t : t - 1; // 抄的時候又寫好一份：先畫這個，下一次再抄（每一樣都會檢查，壞的也只是難看）
    return true;
}

void canvas::draw(volatile uint32_t* fb, const svc::ScreenInfo& s, const text::Page& pane, const text::States& font, bool all) {
    const int W = int(s.width), H = int(text::picture_height(s.height)), each = int(kDots / s.width) < text::kGlyphH ? int(kDots / s.width) : text::kGlyphH;
    if (all) low.open(fb + uint64_t(H) * s.stride, s.width, s.height - uint32_t(H), s.stride, s.format);
    tail_of(pane, tail);
    low.draw(tail, nullptr, font);
    if ((!changed && !all) || each < 1) return;
    changed = false;
    for (int top = 0, k = 0; top < H && k < int(kMaxStrips); top += each, ++k) {
        const int bottom = top + each < H ? top + each : H;
        for (int i = 0; i < (bottom - top) * W; ++i) strip[i] = kRgb[0];
        auto fill = [&](int x0, int y0, int x1, int y1, uint32_t c) {
            x0 = x0 < 0 ? 0 : x0; x1 = x1 > W ? W : x1; y0 = y0 < top ? top : y0; y1 = y1 > bottom ? bottom : y1;
            for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) strip[(y - top) * W + x] = c;
        };
        for (uint32_t i = 0; i < count; ++i) {
            const picture::Item& it = item[i];
            if (it.color >= picture::Color::kCount) continue;
            const uint32_t c = kRgb[uint32_t(it.color)];
            const int x = it.x, y = it.y, x1 = x + it.w, y1 = y + it.h;
            switch (it.kind) {
            case picture::Kind::Fill: fill(x, y, x1, y1, c); break;
            case picture::Kind::Frame:
                if (y >= bottom || y1 <= top) break;
                fill(x, y, x1, y + 2, c); fill(x, y1 - 2, x1, y1, c); fill(x, y, x + 2, y1, c); fill(x1 - 2, y, x1, y1, c);
                break;
            case picture::Kind::Arrow:
                for (int d = 0; d < 8; ++d) { // 離尖端 d 點，寬 2 × (d × 3 / 4) + 1
                    const int r = d * 3 / 4;
                    if (it.w == 2) fill(x - r, y - d, x + r + 1, y - d + 1, c);
                    else { const int at = it.w ? x + d : x - d; fill(at, y - r, at + 1, y + r + 1, c); }
                }
                break;
            case picture::Kind::Text: {
                if (y >= bottom || y + text::kGlyphH <= top) break;
                char words[sizeof it.text + 1];
                for (uint32_t k = 0; k <= sizeof it.text; ++k) words[k] = k < it.n && k < sizeof it.text ? it.text[k] : 0;
                const char* p = words;
                for (int at = x; *p && at < W;) {
                    const uint32_t code = text::decode(p);
                    const int w = code < 0x80 ? text::kGlyphW : 2 * text::kGlyphW;
                    for (int gy = y < top ? top - y : 0; gy < text::kGlyphH && y + gy < bottom; ++gy)
                        for (int gx = 0; gx < w; ++gx)
                            if (const uint8_t v = at + gx >= 0 && at + gx < W ? text::alpha(uint16_t(code), gx, gy, font) : 0) { uint32_t& d = strip[(y + gy - top) * W + at + gx]; d = mix(d, c, v); }
                    at += w;
                }
                break;
            }
            default: break;
            }
        }
        uint64_t h = 0xCBF29CE484222325ull;
        for (int i = 0; i < (bottom - top) * W; ++i) h = (h ^ strip[i]) * 0x100000001B3ull;
        if (drawn[k] == h && !all) continue;
        drawn[k] = h;
        const bool swap = s.format != 1; // 0 = RGBX
        for (int y = top; y < bottom; ++y)
            for (int x = 0; x < W; ++x) { const uint32_t v = strip[(y - top) * W + x]; fb[uint64_t(y) * s.stride + uint32_t(x)] = swap ? (v & 0xFF00) | v >> 16 | (v & 0xFF) << 16 : v; }
    }
}
