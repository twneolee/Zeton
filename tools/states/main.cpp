// zeton-states — 建置時產生 services/states.tbl（格式：include/zeton/states.h）
//   zeton-states cjk18.bin -o states.tbl [--all] <服務>=<主圖.scxml>…     --all：整套中文字都放進去（螢幕上的命令列什麼字都可能印），不然只放說明用到的
// 說明：和 state 的開頭標籤同一行、緊接在後面的註解 <!-- 中文名稱：做什麼 -->。直譯器不看註解，所以自己掃一遍原文。
// 字型裡沒有的字提醒一次，畫面上是方框。
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>
#include <zeton/states.h>

using namespace zeton::states;

namespace {
bool read(const char* path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(f), {});
    if (!f.good() && !f.eof()) { std::fprintf(stderr, "zeton-states: cannot read %s\n", path); return false; }
    return !out.empty() || (std::fprintf(stderr, "zeton-states: %s is empty\n", path), false);
}
std::string attr(const std::string& tag, const std::string& name) {
    for (size_t i = 0; (i = tag.find(name, i)) != std::string::npos; ++i) {
        if (!std::strchr(" \t\r\n", tag[i - 1])) continue;
        size_t k = i + name.size();
        while (k < tag.size() && std::strchr(" \t\r\n=", tag[k])) ++k;
        if (k >= tag.size() || (tag[k] != '"' && tag[k] != '\'')) continue;
        const size_t e = tag.find(tag[k], k + 1);
        return e == std::string::npos ? "" : tag.substr(k + 1, e - k - 1);
    }
    return "";
}
struct Found { std::string id, note; uint32_t depth; };
bool scan(const std::string& s, std::vector<Found>& out) {
    uint32_t depth = 0;
    for (size_t i = 0; (i = s.find('<', i)) != std::string::npos;) {
        if (!s.compare(i, 4, "<!--")) {
            const size_t e = s.find("-->", i);
            if (e == std::string::npos) return false;
            i = e + 3;
            continue;
        }
        size_t e = i + 1;
        for (char q = 0; e < s.size() && (q || s[e] != '>'); ++e) // 屬性裡可以有 >
            if (q ? s[e] == q : s[e] == '"' || s[e] == '\'') q = q ? 0 : s[e];
        if (e >= s.size()) return false;
        const std::string tag = s.substr(i + 1, e - i - 1);
        i = e + 1;
        const bool close = tag[0] == '/';
        std::string name = tag.substr(close, tag.find_first_of(" \t\r\n/", close) - close);
        if (const size_t c = name.find(':'); c != std::string::npos) name.erase(0, c + 1);
        if (name != "state" && name != "parallel" && name != "final") continue;
        if (close) { if (!depth) return false; --depth; continue; }
        Found f{attr(tag, "id"), "", depth};
        if (tag.back() != '/') ++depth;
        size_t k = i;
        while (k < s.size() && (s[k] == ' ' || s[k] == '\t')) ++k;
        if (!s.compare(k, 4, "<!--")) {
            size_t b = k + 4, z = s.find("-->", b);
            if (z == std::string::npos) return false;
            i = z + 3;
            while (b < z && std::strchr(" \t\r\n", s[b])) ++b;
            while (z > b && std::strchr(" \t\r\n", s[z - 1])) --z;
            f.note = s.substr(b, z - b);
            for (char& c : f.note) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        }
        if (!f.id.empty()) out.push_back(f);
    }
    return depth == 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 5 || std::strcmp(argv[2], "-o")) { std::fprintf(stderr, "usage: zeton-states cjk18.bin -o states.tbl service=chart.scxml ...\n"); return 2; }
    std::string font;
    if (!read(argv[1], font)) return 1;
    uint32_t total = 0;
    if (font.size() < 8 || font.compare(0, 4, "ZCJK")) { std::fprintf(stderr, "zeton-states: %s is not a font\n", argv[1]); return 1; }
    std::memcpy(&total, font.data() + 4, 4);
    if (font.size() != 8 + uint64_t(total) * (2 + kGlyphBytes)) { std::fprintf(stderr, "zeton-states: %s is truncated\n", argv[1]); return 1; }
    std::map<uint32_t, const char*> glyphs;
    for (uint32_t i = 0; i < total; ++i) {
        uint16_t c;
        std::memcpy(&c, font.data() + 8 + i * 2, 2);
        glyphs[c] = font.data() + 8 + total * 2 + i * kGlyphBytes;
    }

    std::vector<Chart> charts;
    std::vector<State> states;
    std::string text(1, '\0'); // 位移 0 留給「沒有」
    std::map<uint32_t, const char*> used;
    std::string missing;
    const bool all = !std::strcmp(argv[4], "--all");
    if (all) used = glyphs;
    for (int a = 4 + all; a < argc; ++a) {
        const char* eq = std::strchr(argv[a], '=');
        std::string s;
        std::vector<Found> f;
        if (!eq || eq == argv[a] || eq - argv[a] > 31) { std::fprintf(stderr, "zeton-states: bad argument %s\n", argv[a]); return 1; }
        if (!read(eq + 1, s)) return 1;
        if (!scan(s, f)) { std::fprintf(stderr, "zeton-states: %s: cannot parse\n", eq + 1); return 1; }
        Chart c{};
        std::memcpy(c.name, argv[a], size_t(eq - argv[a]));
        c.first = uint32_t(states.size());
        c.count = uint32_t(f.size());
        charts.push_back(c);
        for (const Found& x : f) {
            State st{};
            if (x.id.size() > 31) { std::fprintf(stderr, "zeton-states: %s: state name too long: %s\n", eq + 1, x.id.c_str()); return 1; }
            std::memcpy(st.id, x.id.data(), x.id.size());
            st.depth = x.depth;
            if (!x.note.empty()) { st.note = uint32_t(text.size()); text += x.note; text += '\0'; }
            states.push_back(st);
            for (size_t i = 0; i < x.note.size();) { // UTF-8
                const uint8_t b = uint8_t(x.note[i]);
                const int n = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
                uint32_t code = n == 1 ? b : b & (0x7F >> n);
                for (int k = 1; k < n && i + size_t(k) < x.note.size(); ++k) code = code << 6 | (uint8_t(x.note[i + size_t(k)]) & 63);
                if (n > 1) {
                    if (auto g = glyphs.find(code); g != glyphs.end()) used[code] = g->second;
                    else if (const std::string one = x.note.substr(i, size_t(n)); missing.find(one) == std::string::npos) missing += one;
                }
                i += size_t(n);
            }
        }
    }
    if (!missing.empty()) std::fprintf(stderr, "zeton-states: warning: not in the font: %s\n", missing.c_str());

    Header h{};
    std::string out(sizeof h, '\0');
    auto add = [&](const void* p, size_t n) { while (out.size() & 7) out += '\0'; const uint32_t at = uint32_t(out.size()); out.append(static_cast<const char*>(p), n); return at; };
    h.magic = kMagic;
    h.version = kVersion;
    const uint32_t base = add(text.data(), text.size());
    for (State& s : states) if (s.note) s.note += base;
    h.charts = add(charts.data(), charts.size() * sizeof(Chart));
    h.chart_count = uint32_t(charts.size());
    h.states = add(states.data(), states.size() * sizeof(State));
    h.state_count = uint32_t(states.size());
    std::string codes, bits;
    for (const auto& [c, p] : used) { const uint16_t v = uint16_t(c); codes.append(reinterpret_cast<const char*>(&v), 2); bits.append(p, kGlyphBytes); }
    h.codes = add(codes.data(), codes.size());
    h.bits = add(bits.data(), bits.size());
    h.glyph_count = uint32_t(used.size());
    h.size = uint32_t(out.size());
    std::memcpy(out.data(), &h, sizeof h);
    std::ofstream o(argv[3], std::ios::binary);
    o.write(out.data(), std::streamsize(out.size()));
    if (!o.good()) { std::fprintf(stderr, "zeton-states: cannot write %s\n", argv[3]); return 1; }
    std::printf("%s: %zu chart(s), %zu state(s), %zu glyph(s), %zu bytes\n", argv[3], charts.size(), states.size(), used.size(), out.size());
}
