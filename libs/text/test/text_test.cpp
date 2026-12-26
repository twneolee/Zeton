#include "../text.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
using namespace zeton;
using namespace zeton::text;
static int g_n = 0;
#define CHECK(x) do { ++g_n; if (!(x)) { std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

int main(int, char** argv) {
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<char> raw{std::istreambuf_iterator<char>(f), {}};
    std::vector<uint64_t> buf(raw.size() / 8 + 1);
    std::memcpy(buf.data(), raw.data(), raw.size());
    // ---- 表 ----
    States t;
    CHECK(t.open(buf.data(), raw.size()));
    const auto* c = t.chart("z-b");
    CHECK(c && c->count == 5 && !t.chart("z-c"));
    const struct { const char *id, *note; uint32_t depth; } want[] = {{"one", "外面：說明", 0}, {"two", "裡面 → a", 1}, {"three", "", 0}, {"four", "", 1}, {"end", "結束𠮷", 0}};
    for (uint32_t i = 0; i < 5; ++i) CHECK(!std::strcmp(t.state(c, i)->id, want[i].id) && !std::strcmp(t.note(t.state(c, i)), want[i].note) && t.state(c, i)->depth == want[i].depth);
    CHECK(t.glyph(0x5916) && t.glyph(0x2192) && !t.glyph(0x4E00));
    // 壞掉的表：不能讀到外面（位址檢查會抓）
    std::srand(1);
    int opened = 0;
    for (int round = 0; round < 200000; ++round) {
        auto bad = std::vector<uint64_t>(buf);
        auto* p = reinterpret_cast<uint8_t*>(bad.data());
        const size_t at = round % 4 ? size_t(std::rand()) % 48 : size_t(std::rand()) % raw.size();
        p[at] = uint8_t(std::rand());
        States s;
        if (!s.open(bad.data(), raw.size())) continue;
        ++opened;
        if (const auto* ch = s.chart("z-a")) for (uint32_t i = 0; i < ch->count; ++i) { volatile size_t n = std::strlen(s.state(ch, i)->id) + std::strlen(s.note(s.state(ch, i))); (void)n; }
        for (uint32_t code = 0x80; code < 0x10000; code += 257) if (const uint8_t* g = s.glyph(uint16_t(code))) { volatile uint8_t x = uint8_t(g[0] ^ g[states::kGlyphBytes - 1]); (void)x; }
    }
    CHECK(opened > 1000);
    CHECK(!t.open(buf.data(), raw.size() - 1) && !t.open(nullptr, 0) && t.open(buf.data(), raw.size()));

    // ---- 文字頁 ----
    constexpr uint32_t W = 200, H = 100, S = 210;
    std::vector<uint32_t> fb(S * H + 1, 0xDEADBEEF);
    static Page p;
    p.cols = Screen::fit_cols(W);
    p.rows = Screen::fit_rows(H);
    CHECK(p.cols == 20 && p.rows == 4 && Screen::fit_cols(5000) == kCols && Screen::fit_rows(5) == 0);
    p.magic = Page::kMagic;
    static Screen s;
    s.open(fb.data(), W, H, S, 1);
    put(p, 0, "ab外c", kText);
    CHECK(p.changes == 1 && p.cell[0][2] == 0x5916 && p.cell[0][3] == kWide && p.cell[0][4] == 'c');
    put(p, 0, "ab外c", kText);
    CHECK(p.changes == 1);                       // 一樣就不算變
    put(p, 0, "ab外c", kGood);
    CHECK(p.changes == 2);
    put(p, 1, "0123456789012345678外x", kText);  // 只剩一格放不下中文：切掉
    CHECK(p.cell[1][18] == '8' && p.cell[1][19] == ' ');
    put(p, 9, "x", kText);                       // 超出畫面
    put(p, 2, "\xE5\xA4z\xFF", kText);           // 壞掉的 UTF-8
    CHECK(p.cell[2][0] == '?' && p.cell[2][1] == 'z' && p.cell[2][2] == '?');

    s.draw(p, nullptr, t);
    auto snapshot = fb;
    auto lit = [&](uint32_t row, uint32_t col) { int n = 0; for (uint32_t y = 0; y < 18; ++y) for (uint32_t x = 0; x < 9; ++x) n += fb[(8 + row * 18 + y) * S + 8 + col * 9 + x] != 0x101418; return n; };
    CHECK(lit(0, 0) && lit(0, 2) && lit(0, 3) && !lit(0, 5) && fb[S * H] == 0xDEADBEEF && fb[W] == 0xDEADBEEF);
    // 只畫有變的字：把畫面塗掉，再畫一次，沒變的不會回來
    std::fill(fb.begin(), fb.end(), 0x101418);
    s.draw(p, nullptr, t);
    CHECK(!lit(0, 0) && !lit(0, 2));
    put(p, 0, "ab外d", kGood);
    s.draw(p, nullptr, t);
    CHECK(!lit(0, 0) && !lit(0, 2) && lit(0, 4));
    // 換人畫：重新打開就整個重畫，和一路畫下來的一樣
    auto fresh = [&] { static Screen n; std::fill(fb.begin(), fb.end(), 0); n.open(fb.data(), W, H, S, 1); n.draw(p, nullptr, t); };
    fresh();
    snapshot = fb;
    s.open(fb.data(), W, H, S, 1);
    s.draw(p, nullptr, t);
    CHECK(fb == snapshot);
    // 一直亂改內容（含讀到一半的）：一路只畫有變的，最後要和整個重畫一樣，也不能寫到外面
    const char* const bits[] = {"a", "外", " ", "說明", "z-", "→"};
    for (int round = 0; round < 3000; ++round) {
        if (round % 3) {
            std::string line;
            for (int k = std::rand() % 14; k > 0; --k) line += bits[std::rand() % 6];
            put(p, uint32_t(std::rand()) % 4, line.c_str(), Color(std::rand() % kColors));
        } else {
            p.cell[std::rand() % 4][std::rand() % 20] = std::rand() % 2 ? kWide : uint16_t(std::rand());
            p.color[std::rand() % 4] = uint8_t(std::rand());
            p.changes = p.changes + 1;
        }
        s.draw(p, nullptr, t);
        if (round % 50) continue;
        snapshot = fb;
        fresh();
        for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) if (fb[y * S + x] != snapshot[y * S + x]) { std::printf("FAILED: round %d differs at %u,%u\n", round, x, y); return 1; }
        ++g_n;
    }
    // 紅藍對調的畫面
    s.open(fb.data(), W, H, S, 0);
    CHECK(fb[0] == 0x181410);
    p.magic = 0; // 還沒準備好的頁：不畫
    s.draw(p, nullptr, t);
    CHECK(!lit(0, 0) || fb[0] == 0x181410);
    std::printf("text: %d checks ok\n", g_n);
}
