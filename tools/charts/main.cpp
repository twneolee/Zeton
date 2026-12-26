// zeton-charts — 建置時產生 services/charts.tbl（格式：include/zeton/flowchart.h）
//   zeton-charts -o charts.tbl <圖.scxml>…     每一張圖用檔名認（z-session.scxml → z-session），記著原文的檢查碼
//
// 排法和白板同一個樣子：state 由上往下一直列；往下走的線在右邊，往回走的在左邊。
//   - 剛好走到下一個的：直接往下畫，字在線旁邊
//   - 其他的：每條線從方塊側邊自己的那一列出來，event 名稱就寫在那一列上，再接到外面的直線。所以字不會互相蓋住
// 不換 state 的轉移不畫（清單和 state 命令看得到）。
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>
#include <zeton/flowchart.h>

using namespace zeton::flow;

namespace {
constexpr int kBox = 36 * kW + 16, kNest = 14, kPad = 6, kLane = 14; // 方塊多寬、每包一層多寬、上下留白、直線之間
struct Node {
    std::string id, note, initial;
    int parent = -1, y = 0, h = 0, end = 0, level = 0; // end：框的底；level：裡面還有幾層
    bool leaf = true, final = false;
    std::vector<std::string> lines;
};
struct Arc { int a, b; std::vector<std::string> events; int ya = 0, yb = 0, lane = 0; bool right = true, straight = false; };

std::string attr(const std::string& tag, const std::string& name) {
    for (size_t i = 0; (i = tag.find(name, i)) != std::string::npos; ++i) {
        if (!i || !std::strchr(" \t\r\n", tag[i - 1])) continue;
        size_t k = i + name.size();
        while (k < tag.size() && std::strchr(" \t\r\n=", tag[k])) ++k;
        if (k >= tag.size() || (tag[k] != '"' && tag[k] != '\'')) continue;
        const size_t e = tag.find(tag[k], k + 1);
        return e == std::string::npos ? "" : tag.substr(k + 1, e - k - 1);
    }
    return "";
}
int cells(const std::string& s) { int n = 0; for (unsigned char c : s) n += c < 0x80 ? 1 : (c & 0xC0) != 0x80 ? 2 : 0; return n; }
std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        const size_t b = s.find_first_not_of(" \t\r\n", i);
        if (b == std::string::npos) break;
        const size_t e = std::min(s.find_first_of(" \t\r\n", b), s.size());
        out.push_back(s.substr(b, e - b));
        i = e;
    }
    return out;
}
std::vector<std::string> wrap(const std::string& s, int most, size_t rows) { // 一個字一個字折；放不下的用「…」
    std::vector<std::string> out(1);
    for (size_t i = 0; i < s.size();) {
        size_t n = 1;
        while (i + n < s.size() && (s[i + n] & 0xC0) == 0x80) ++n;
        std::string c = s.substr(i, n);
        i += n;
        if (n == 1 && c != " ") while (i < s.size() && static_cast<unsigned char>(s[i]) < 0x80 && s[i] != ' ' && cells(c) < most) c += s[i++]; // 英文不從中間切開
        if (cells(out.back()) + cells(c) > most) {
            if (out.size() == rows) { out.back() += "…"; return out; }
            out.emplace_back();
            if (c == " ") continue;
        }
        out.back() += c;
    }
    if (out.back().empty()) out.pop_back();
    return out;
}

struct Raw { int from; std::string event, target; };
bool parse(const std::string& s, std::vector<Node>& nodes, std::vector<Raw>& raw, std::string& initial) {
    std::vector<int> open; // -1 = 不是 state 的標籤不進來
    for (size_t i = 0; (i = s.find('<', i)) != std::string::npos;) {
        if (!s.compare(i, 4, "<!--")) {
            const size_t e = s.find("-->", i);
            if (e == std::string::npos) return false;
            i = e + 3;
            continue;
        }
        size_t e = i + 1;
        for (char q = 0; e < s.size() && (q || s[e] != '>'); ++e)
            if (q ? s[e] == q : s[e] == '"' || s[e] == '\'') q = q ? 0 : s[e];
        if (e >= s.size()) return false;
        const std::string tag = s.substr(i + 1, e - i - 1);
        i = e + 1;
        const bool close = tag[0] == '/';
        std::string name = tag.substr(close, tag.find_first_of(" \t\r\n/", close) - close);
        if (const size_t c = name.find(':'); c != std::string::npos) name.erase(0, c + 1);
        if (name == "scxml" && !close) initial = attr(tag, "initial");
        if (name == "transition" && !close && !open.empty()) raw.push_back({open.back(), attr(tag, "event"), attr(tag, "target")});
        if (name != "state" && name != "parallel" && name != "final") continue;
        if (close) { if (open.empty()) return false; open.pop_back(); continue; }
        Node n;
        n.id = attr(tag, "id");
        n.initial = attr(tag, "initial");
        n.final = name == "final";
        n.parent = open.empty() ? -1 : open.back();
        if (n.parent >= 0) nodes[size_t(n.parent)].leaf = false;
        size_t k = i;
        while (k < s.size() && (s[k] == ' ' || s[k] == '\t')) ++k;
        if (!s.compare(k, 4, "<!--")) {
            size_t b = k + 4, z = s.find("-->", b);
            if (z == std::string::npos) return false;
            i = z + 3;
            for (const auto& w : words(s.substr(b, z - b))) n.note += (n.note.empty() ? "" : " ") + w;
        }
        if (tag.back() != '/') open.push_back(int(nodes.size()));
        nodes.push_back(n);
    }
    return open.empty() && !nodes.empty();
}

struct Out {
    std::vector<Chart> charts;
    std::vector<State> states;
    std::vector<Item> items;
    std::string text = std::string(1, '\0');
    uint32_t say(const std::string& s) { const auto at = uint32_t(text.size()); text += s; text += '\0'; return at; }
};

bool chart(const std::string& service, const std::string& file, Out& out) {
    std::ifstream f(file, std::ios::binary);
    const std::string s{std::istreambuf_iterator<char>(f), {}};
    std::vector<Node> n;
    std::vector<Raw> raw;
    std::string initial;
    if (!parse(s, n, raw, initial)) { std::fprintf(stderr, "zeton-charts: %s: cannot parse\n", file.c_str()); return false; }
    std::map<std::string, int> index;
    for (size_t i = 0; i < n.size(); ++i) index[n[i].id] = int(i);
    for (size_t i = n.size(); i--;) if (n[i].parent >= 0) n[size_t(n[i].parent)].level = std::max(n[size_t(n[i].parent)].level, n[i].level + 1);

    std::vector<Arc> arcs;
    for (const Raw& r : raw)
        for (const auto& t : words(r.target)) {
            if (!index.count(t)) { std::fprintf(stderr, "zeton-charts: %s: no state %s\n", file.c_str(), t.c_str()); return false; }
            const int b = index[t];
            auto same = std::find_if(arcs.begin(), arcs.end(), [&](const Arc& a) { return a.a == r.from && a.b == b; });
            if (same == arcs.end()) { arcs.push_back({r.from, b, {}}); same = arcs.end() - 1; }
            for (const auto& e : words(r.event)) if (std::find(same->events.begin(), same->events.end(), e) == same->events.end()) same->events.push_back(e);
        }
    std::vector<int> next(n.size(), -1); // 下一個方塊，同一層
    for (size_t i = 0, last = n.size(); i < n.size(); ++i) {
        if (!n[i].leaf) { last = n.size(); continue; }
        if (last < n.size() && n[last].parent == n[i].parent) next[last] = int(i);
        last = i;
    }
    for (Arc& a : arcs) {
        a.straight = next[size_t(a.a)] == a.b;
        a.right = a.b > a.a;
        // 從大框走到自己裡面：往下，畫右邊；從裡面走到外面的大框：往回，畫左邊
    }
    // 每個方塊（或框的標題）幾列：字，和兩邊各有幾條線
    auto rows = [&](int i, bool right) { int r = 0; for (const Arc& a : arcs) if (!a.straight && a.right == right) r += (a.a == i ? std::max<int>(1, int(a.events.size())) : 0) + (a.b == i ? 1 : 0); return r; };
    int y = 40;
    std::vector<int> open;
    auto close_to = [&](int parent) { while (!open.empty() && open.back() != parent) { n[size_t(open.back())].end = y; y += 16; open.pop_back(); } };
    for (size_t i = 0; i < n.size(); ++i) {
        close_to(n[i].parent);
        Node& x = n[i];
        x.lines = wrap(x.note, x.leaf ? 36 : 36, x.leaf ? 3 : 2);
        x.y = y;
        x.h = std::max({int(1 + x.lines.size()), rows(int(i), true), rows(int(i), false)}) * kH + 2 * kPad;
        y += x.h;
        if (!x.leaf) { open.push_back(int(i)); y += 6; continue; }
        int gap = 16;
        for (const Arc& a : arcs) if (a.straight && a.a == int(i)) gap = std::max<int>(1, int(a.events.size())) * kH + 14;
        y += gap;
    }
    close_to(-1);
    while (!open.empty()) { n[size_t(open.back())].end = y; y += 16; open.pop_back(); }
    const int height = y + 8;
    // 線在哪一列
    std::vector<int> used[2] = {std::vector<int>(n.size(), 0), std::vector<int>(n.size(), 0)};
    auto take = [&](int i, bool right, int k) { int& u = used[right][size_t(i)]; const int at = n[size_t(i)].y + kPad + u * kH + kH / 2; u += k; return at; };
    for (Arc& a : arcs) if (!a.straight) a.yb = take(a.b, a.right, 1); // 進來的在上面
    for (Arc& a : arcs) if (!a.straight) a.ya = take(a.a, a.right, std::max<int>(1, int(a.events.size())));
    int zone[2] = {30, 30}, lanes[2] = {0, 0};
    for (const Arc& a : arcs) if (!a.straight) for (const auto& e : a.events) zone[a.right] = std::max(zone[a.right], cells(e) * kW + 26);
    std::vector<Arc*> order;
    for (Arc& a : arcs) if (!a.straight) order.push_back(&a);
    std::stable_sort(order.begin(), order.end(), [](const Arc* p, const Arc* q) { return std::abs(p->ya - p->yb) < std::abs(q->ya - q->yb); }); // 短的在裡面
    for (size_t i = 0; i < order.size(); ++i) {
        Arc& a = *order[i];
        for (bool again = true; again;) {
            again = false;
            for (size_t k = 0; k < i; ++k) {
                const Arc& o = *order[k];
                if (o.right == a.right && o.lane == a.lane && std::min(o.ya, o.yb) - 6 < std::max(a.ya, a.yb) && std::min(a.ya, a.yb) < std::max(o.ya, o.yb) + 6) { ++a.lane; again = true; break; }
            }
        }
        lanes[a.right] = std::max(lanes[a.right], a.lane + 1);
    }
    int deep = 0;
    for (const Node& x : n) deep = std::max(deep, x.level);
    const int half = kBox / 2 + deep * kNest, left = half + zone[0] + lanes[0] * kLane + 10, width = left + half + zone[1] + lanes[1] * kLane + 10;
    if (width > 1264) std::fprintf(stderr, "zeton-charts: %s is %d wide, a 1280 screen cuts it off\n", service.c_str(), width);

    Chart c{};
    std::memcpy(c.name, service.data(), service.size());
    c.sum = sum(s.data(), s.size());
    c.state = uint32_t(out.states.size());
    c.item = uint32_t(out.items.size());
    c.width = width;
    c.height = height;
    auto add = [&](Kind k, int st, int x, int y0, int w, int h, uint32_t text = 0, uint8_t dir = 0) { out.items.push_back({k, dir, uint16_t(st), int16_t(x), int16_t(y0), int16_t(w), int16_t(h), text}); };
    auto edge = [&](int i, bool right) { const int e = kBox / 2 + n[size_t(i)].level * kNest; return left + (right ? e : -e); };
    for (size_t i = 0; i < n.size(); ++i) if (!n[i].leaf) add(Kind::Frame, int(i), edge(int(i), false), n[i].y, edge(int(i), true) - edge(int(i), false), n[i].end - n[i].y);
    for (const Arc& a : arcs) {
        if (a.straight) {
            const int y0 = n[size_t(a.a)].y + n[size_t(a.a)].h, y1 = n[size_t(a.b)].y;
            add(Kind::Line, a.a, left - 1, y0, 2, y1 - y0 - 4);
            add(Kind::Arrow, a.a, left, y1 - 1, 0, 0, 0, 2);
            for (size_t k = 0; k < a.events.size(); ++k) add(Kind::Label, a.a, left + 10, y0 + 5 + int(k) * kH, 0, 0, out.say(a.events[k]));
            continue;
        }
        const int d = a.right ? 1 : -1, xa = edge(a.a, a.right), xb = edge(a.b, a.right), x = left + d * (half + zone[a.right] + a.lane * kLane);
        add(Kind::Line, a.a, std::min(xa, x), a.ya, std::abs(x - xa) + 1, 2);
        add(Kind::Line, a.a, x - (a.right ? 0 : 1), std::min(a.ya, a.yb), 2, std::abs(a.ya - a.yb) + 2);
        add(Kind::Line, a.a, std::min(xb, x) + (a.right ? 4 : 0), a.yb, std::abs(x - xb) - 3, 2);
        add(Kind::Arrow, a.a, xb + d, a.yb + 1, 0, 0, 0, a.right ? 1 : 0);
        const int from = left + d * (half + 8);
        for (size_t k = 0; k < a.events.size(); ++k) { const int w = cells(a.events[k]) * kW; add(Kind::Label, a.a, a.right ? from : from - w, a.ya - kH / 2 + int(k) * kH, w, kH, out.say(a.events[k])); }
    }
    for (size_t i = 0; i < n.size(); ++i) {
        const Node& x = n[i];
        const bool first = x.parent < 0 ? x.id == initial : n[size_t(x.parent)].initial == x.id;
        if (x.leaf) add(Kind::Box, int(i), left - kBox / 2, x.y, kBox, x.h);
        if (x.leaf && x.final) add(Kind::Frame, int(i), left - kBox / 2 + 4, x.y + 4, kBox - 8, x.h - 8);
        if (first && x.parent < 0) { add(Kind::Line, int(i), left - 1, x.y - 24, 2, 20); add(Kind::Line, int(i), left - 5, x.y - 32, 10, 10); add(Kind::Arrow, int(i), left, x.y - 1, 0, 0, 0, 2); }
        add(Kind::Name, int(i), left - kBox / 2 + 8, x.y + kPad, 0, 0, out.say((first && x.parent >= 0 ? "● " : "") + x.id));
        for (size_t k = 0; k < x.lines.size(); ++k) add(Kind::Note, int(i), left - kBox / 2 + 8, x.y + kPad + int(k + 1) * kH, 0, 0, out.say(x.lines[k]));
        State st{};
        if (x.id.size() > 31) { std::fprintf(stderr, "zeton-charts: %s: state name too long: %s\n", file.c_str(), x.id.c_str()); return false; }
        std::memcpy(st.id, x.id.data(), x.id.size());
        st.y = x.y;
        st.height = x.h;
        st.parent = x.parent;
        out.states.push_back(st);
    }
    c.state_count = uint32_t(out.states.size()) - c.state;
    c.item_count = uint32_t(out.items.size()) - c.item;
    out.charts.push_back(c);
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 4 || std::strcmp(argv[1], "-o")) { std::fprintf(stderr, "usage: zeton-charts -o charts.tbl chart.scxml ...\n"); return 2; }
    Out o;
    for (int a = 3; a < argc; ++a) {
        const std::string file = argv[a];
        const size_t cut = file.find_last_of("/\\") + 1, dot = file.rfind(".scxml");
        if (dot == std::string::npos || dot <= cut || dot - cut > 31) { std::fprintf(stderr, "zeton-charts: bad argument %s\n", argv[a]); return 1; }
        if (!chart(file.substr(cut, dot - cut), file, o)) return 1;
    }
    Header h{kMagic, kVersion, 0, sizeof(Header), uint32_t(o.charts.size()), 0, uint32_t(o.states.size()), 0, uint32_t(o.items.size()), 0, 0};
    h.states = h.charts + uint32_t(o.charts.size() * sizeof(Chart));
    h.items = h.states + uint32_t(o.states.size() * sizeof(State));
    h.text = h.items + uint32_t(o.items.size() * sizeof(Item));
    h.size = h.text + uint32_t(o.text.size());
    std::ofstream f(argv[2], std::ios::binary);
    auto put = [&](const void* p, size_t n) { f.write(static_cast<const char*>(p), std::streamsize(n)); };
    put(&h, sizeof h);
    put(o.charts.data(), o.charts.size() * sizeof(Chart));
    put(o.states.data(), o.states.size() * sizeof(State));
    put(o.items.data(), o.items.size() * sizeof(Item));
    put(o.text.data(), o.text.size());
    if (!f) { std::fprintf(stderr, "zeton-charts: cannot write %s\n", argv[2]); return 1; }
    size_t most = 0;
    for (const Chart& c : o.charts) most = std::max<size_t>(most, c.item_count);
    std::printf("%s: %zu chart(s), %zu item(s), at most %zu in one, %u bytes\n", argv[2], o.charts.size(), o.items.size(), most, h.size);
}
