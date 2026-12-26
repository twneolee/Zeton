// Zeton libs/text — 文字頁和畫字，z-init 和 z-gfx 共用
#include "text.h"
#include "../../boot/uefi/font.h"

namespace zeton::text {

namespace {
using uefi::font::kCellW, uefi::font::kCellH;
static_assert(states::kWideW == 2 * kCellW && states::kWideH == kCellH);
constexpr uint32_t kMargin = 8, kBg = 0x101418;
constexpr uint32_t kRgb[kColors] = {0xC8D0D8, 0x788088, 0x7FD48A, 0xFFD27F, 0xFF8080};

bool same(const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }
} // namespace

uint32_t decode(const char*& s) { // UTF-8；壞掉的當成 '?'
    const auto u = [&](int i) { return uint8_t(s[i]); };
    const uint32_t b = u(0);
    const int n = b < 0x80 ? 1 : b >> 5 == 6 ? 2 : b >> 4 == 14 ? 3 : b >> 3 == 30 ? 4 : 0;
    uint32_t v = n == 1 ? b : b & (0x7Fu >> n);
    for (int i = 1; i < n; ++i) {
        if (u(i) >> 6 != 2) { s += i; return '?'; }
        v = v << 6 | (u(i) & 63);
    }
    s += n ? n : 1;
    return n && v < 0xFFFF ? v : '?';
}
uint8_t alpha(uint16_t code, int x, int y, const States& font) {
    if (code < 0x80) return code < ' ' || code > 126 ? 0 : uefi::font::kAscii[((code - ' ') * kCellH + y) * kCellW + x];
    constexpr int w = 2 * kCellW;
    if (const uint8_t* a = font.glyph(code)) { const int i = y * w + x; return uint8_t((a[i / 4] >> 2 * (i % 4) & 3) * 85); }
    return x >= 2 && x < w - 2 && y >= 3 && y < kCellH - 1 && (x == 2 || x == w - 3 || y == 3 || y == kCellH - 2) ? 255 : 0; // 字型沒有：方框
}

void put(Page& p, uint32_t row, const char* s, Color color) {
    const uint32_t cols = p.cols < kCols ? p.cols : kCols;
    if (row >= kRows || row >= p.rows) return;
    bool changed = p.color[row] != color;
    auto set = [&](uint32_t c, uint16_t v) { if (p.cell[row][c] != v) { p.cell[row][c] = v; changed = true; } };
    p.color[row] = color;
    uint32_t c = 0;
    while (*s && c < cols) {
        uint32_t v = decode(s);
        if (v < 0x80) set(c++, uint16_t(v < ' ' || v == 127 ? ' ' : v));
        else if (c + 2 > cols) break;
        else { set(c++, uint16_t(v)); set(c++, kWide); }
    }
    while (c < cols) set(c++, ' ');
    if (!changed) return;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    p.changes = p.changes + 1;
}

bool States::open(const void* data, uint64_t size) {
    using namespace states;
    at = static_cast<const uint8_t*>(data);
    auto fits = [&](uint32_t off, uint64_t n, uint32_t each) { return off % (each < 8 ? 2 : 8) == 0 && off >= sizeof(Header) && off <= size && n * each <= size - off; };
    bool ok = data && size >= sizeof(Header) && h().magic == kMagic && h().version == kVersion && h().size == size && fits(h().charts, h().chart_count, sizeof(Chart)) &&
              fits(h().states, h().state_count, sizeof(State)) && fits(h().codes, h().glyph_count, 2) && h().bits <= size && uint64_t(h().glyph_count) * kGlyphBytes <= size - h().bits;
    ok = ok && !at[h().charts - 1]; // 說明都在 Chart[] 前面，最後一個字是 0：不會讀過頭
    for (uint32_t i = 0; ok && i < h().chart_count; ++i) {
        const Chart& c = reinterpret_cast<const Chart*>(at + h().charts)[i];
        ok = !c.name[31] && c.first <= h().state_count && c.count <= h().state_count - c.first;
    }
    for (uint32_t i = 0; ok && i < h().state_count; ++i) {
        const State& s = reinterpret_cast<const State*>(at + h().states)[i];
        ok = !s.id[31] && s.note < h().charts;
    }
    if (!ok) at = nullptr;
    return ok;
}
const states::Chart* States::chart(const char* service) const {
    for (uint32_t i = 0; at && i < h().chart_count; ++i) {
        auto* c = reinterpret_cast<const states::Chart*>(at + h().charts) + i;
        if (same(c->name, service)) return c;
    }
    return nullptr;
}
const uint8_t* States::glyph(uint16_t code) const {
    if (!at) return nullptr;
    auto* codes = reinterpret_cast<const uint16_t*>(at + h().codes);
    for (uint32_t lo = 0, hi = h().glyph_count; lo < hi;) {
        const uint32_t mid = (lo + hi) / 2;
        if (codes[mid] == code) return at + h().bits + mid * states::kGlyphBytes;
        codes[mid] < code ? lo = mid + 1 : hi = mid;
    }
    return nullptr;
}

uint32_t Screen::fit_cols(uint32_t w) { const uint32_t n = w > 2 * kMargin ? (w - 2 * kMargin) / uint32_t(kCellW) : 0; return n < kCols ? n : kCols; }
uint32_t picture_height(uint32_t h) { const uint32_t low = kPictureRows * uint32_t(kCellH) + 2 * kMargin; return h > 2 * low ? h - low : h; }
uint32_t Screen::fit_rows(uint32_t h) { const uint32_t n = h > 2 * kMargin ? (h - 2 * kMargin) / uint32_t(kCellH) : 0; return n < kRows ? n : kRows; }

void Screen::open(volatile uint32_t* pixels, uint32_t w, uint32_t h, uint32_t st, uint32_t format) {
    fb = pixels;
    stride = st;
    const bool rgbx = format != 1;
    cols = fit_cols(w);
    rows = fit_rows(h);
    for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) fb[uint64_t(y) * stride + x] = rgbx ? (kBg & 0xFF00) | kBg >> 16 | (kBg & 0xFF) << 16 : kBg;
    for (uint32_t k = 0; k < kColors; ++k)
        for (uint32_t v = 0; v < 256; ++v) {
            uint32_t out = 0;
            for (int sh = 0; sh < 24; sh += 8) out |= (((kBg >> sh & 255) * (255 - v) + (kRgb[k] >> sh & 255) * v) / 255) << sh;
            ink[k][v] = rgbx ? (out & 0xFF00) | out >> 16 | (out & 0xFF) << 16 : out;
        }
    for (auto& r : shown) for (uint16_t& c : r) c = ' ';
    for (uint8_t& c : color) c = kText;
    fresh = true;
}

void Screen::cell(uint32_t row, uint32_t col, uint16_t code, const uint32_t (&ink)[256], const States& font) {
    const bool wide = code >= 0x80;
    const int w = wide ? 2 * kCellW : kCellW;
    const uint8_t* a = wide ? font.glyph(code) : &uefi::font::kAscii[(code - ' ') * kCellW * kCellH];
    for (int y = 0; y < kCellH; ++y) {
        volatile uint32_t* p = fb + uint64_t(kMargin + row * uint32_t(kCellH) + uint32_t(y)) * stride + kMargin + col * uint32_t(kCellW);
        for (int x = 0; x < w; ++x) {
            uint32_t v; // 0–255
            if (!wide) v = *a++;
            else if (a) { const int i = y * w + x; v = (a[i / 4] >> 2 * (i % 4) & 3) * 85; }
            else v = x >= 2 && x < w - 2 && y >= 3 && y < kCellH - 1 && (x == 2 || x == w - 3 || y == 3 || y == kCellH - 2) ? 255 : 0; // 字型沒有：方框
            p[x] = ink[v];
        }
    }
}

void Screen::draw(const Page& p, const Page* low, const States& font) {
    if (!fb || p.magic != Page::kMagic) return;
    const uint32_t now = p.changes + (low ? low->changes : 0); // 先看這個再讀內容：讀的時候又變了，下一次會再來
    if (!fresh && now == seen) return;
    fresh = false;
    seen = now;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint32_t split = p.lower;
    if (!split || split >= rows || !low || low->magic != Page::kMagic) split = rows;
    for (uint32_t r = 0; r < rows; ++r) {
        const Page& from = r < split ? p : *low;
        const uint32_t at = r < split ? r : r - split;
        const uint8_t had = from.color[at], want = had < kColors ? had : uint8_t(kText);
        const bool recolor = color[r] != want;
        color[r] = want;
        // 先把這一行抄出來、整理成一定畫得出來的樣子：對方可能正在改
        uint16_t line[kCols];
        for (uint32_t c = 0; c < cols; ++c) { const uint16_t v = from.cell[at][c]; line[c] = v < ' ' || v == 127 ? uint16_t(' ') : v; }
        for (uint32_t c = 0; c < cols; ++c) {
            if (line[c] < 0x80) continue;
            if (line[c] != kWide && c + 1 < cols && line[c + 1] == kWide) ++c;
            else line[c] = ' ';
        }
        uint16_t(&old)[kCols] = shown[r];
        for (uint32_t c = 0; c < cols; ++c) {
            if (line[c] == kWide) continue; // 和左半邊一起畫
            const bool wide = line[c] >= 0x80;
            if (old[c] == line[c] && (!wide || old[c + 1] == kWide) && !(recolor && line[c] != ' ')) continue; // 只重畫有變的字
            cell(r, c, line[c], ink[want], font);
        }
        for (uint32_t c = 0; c < cols; ++c) old[c] = line[c];
    }
}

} // namespace zeton::text
