// zeton-scxml-check — 建置服務時比對狀態圖和程式（設計 §10.2）
//   zeton-scxml-check <服務.elf>
// 圖和綁定都從 ELF 裡讀（section zt_charts、zt_bindings），所以檢查的就是真的會跑的那一份。
//   錯誤：圖讀不懂；綁了圖上沒有的圖、state、事件（那個動作永遠不會執行）；<invoke type="scxml"> 的 src 沒有放進程式
//   提醒：什麼動作都沒綁、也沒有可執行內容的葉 state 不提醒——很多 state 本來就只是等事件
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <zeton/names.h>
#include <zeton/scxml/chart.h>

using namespace zeton;

namespace {
std::vector<char> g_file;
int g_errors = 0;
const char* g_name;

void error(const std::string& s) { std::fprintf(stderr, "%s: error: %s\n", g_name, s.c_str()); ++g_errors; }
template <class T> T at(uint64_t off) {
    T v{};
    if (off <= g_file.size() && sizeof v <= g_file.size() - off) std::memcpy(&v, g_file.data() + off, sizeof v);
    else { error("truncated ELF"); std::exit(1); }
    return v;
}
struct Section { std::string name; uint64_t addr, off, size; uint32_t type; };
std::vector<Section> g_sections;
const char* data(uint64_t va, uint64_t* left = nullptr) { // 虛擬位址 → 檔案內容
    for (const auto& s : g_sections)
        if (s.addr && s.type != 8 && va >= s.addr && va < s.addr + s.size && s.off + s.size <= g_file.size()) {
            if (left) *left = s.addr + s.size - va;
            return g_file.data() + s.off + (va - s.addr);
        }
    error("a pointer in the binding table points nowhere");
    std::exit(1);
}
std::string str(uint64_t va) { uint64_t n; const char* p = data(va, &n); return std::string(p, strnlen(p, n)); }
const Section* find(const char* n) { for (const auto& s : g_sections) if (s.name == n) return &s; return nullptr; }

struct Loaded { std::string file, name; scxml::Chart* chart; const scxml::XmlElement* root; };
bool has_event(const scxml::XmlElement* e, const std::string& state, const std::string& ident) {
    for (auto* c = e->first_child; c; c = c->next_sibling) {
        const char* id = scxml::xml_attr(e, "id");
        if (!std::strcmp(scxml::xml_local(c->tag), "transition") && id && state == id)
            if (const char* ev = scxml::xml_attr(c, "event")) {
                std::string all = ev;
                for (size_t i = 0; i < all.size();) {
                    size_t b = all.find_first_not_of(" \t\r\n", i);
                    if (b == std::string::npos) break;
                    size_t n = all.find_first_of(" \t\r\n", b);
                    std::string d = all.substr(b, n == std::string::npos ? n : n - b);
                    i = n == std::string::npos ? all.size() : n;
                    if (d == "*") return true;
                    if (d.size() > 2 && d.substr(d.size() - 2) == ".*") d.resize(d.size() - 2);
                    for (char& ch : d) if (ch == '.' || ch == '-') ch = '_';
                    if (ident == d || ident.rfind(d + "_", 0) == 0) return true; // 前綴也收得到
                }
            }
        if (has_event(c, state, ident)) return true;
    }
    return false;
}
void check_invokes(const scxml::XmlElement* e, const std::vector<Loaded>& charts) {
    for (auto* c = e->first_child; c; c = c->next_sibling) {
        if (!std::strcmp(scxml::xml_local(c->tag), "invoke")) {
            const char *type = scxml::xml_attr(c, "type"), *src = scxml::xml_attr(c, "src");
            if (!type || !std::strcmp(type, "scxml")) {
                bool ok = false;
                for (size_t i = 1; i < charts.size(); ++i) ok |= src && charts[i].file == src;
                if (!ok) error(std::string("<invoke src=\"") + (src ? src : "") + "\">: no ZT_CHART with that name");
            }
        }
        check_invokes(c, charts);
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: zeton-scxml-check service.elf\n"); return 2; }
    g_name = argv[1];
    std::ifstream f(argv[1], std::ios::binary);
    g_file.assign(std::istreambuf_iterator<char>(f), {});
    if (g_file.size() < 64 || std::memcmp(g_file.data(), "\x7f" "ELF\2\1", 6)) { error("not a 64-bit ELF"); return 1; }
    const auto shoff = at<uint64_t>(40);
    const auto shnum = at<uint16_t>(60), shstr = at<uint16_t>(62);
    const auto stroff = at<uint64_t>(shoff + shstr * 64ull + 24);
    for (int i = 0; i < shnum; ++i) {
        const uint64_t h = shoff + uint64_t(i) * 64, n = stroff + at<uint32_t>(h);
        if (n >= g_file.size()) { error("truncated ELF"); return 1; }
        g_sections.push_back({std::string(g_file.data() + n, strnlen(g_file.data() + n, g_file.size() - n)), at<uint64_t>(h + 16), at<uint64_t>(h + 24), at<uint64_t>(h + 32), at<uint32_t>(h + 4)});
    }
    const Section *charts = find("zt_charts"), *binds = find("zt_bindings");
    if (!charts || !charts->size || !find(".zeton.service")) { error("not a Zeton service (no ZT_CHART or no service description)"); return 1; }

    std::vector<Loaded> loaded;
    static scxml::Hooks hooks;
    hooks.on_invoke = [](void*, int, const char*, const char*, const char*) {};
    for (uint64_t o = 0; o < charts->size; o += 24) {
        const uint64_t name = at<uint64_t>(charts->off + o), b = at<uint64_t>(charts->off + o + 8), e = at<uint64_t>(charts->off + o + 16);
        auto* arena = new scxml::Arena;
        arena->capacity = 1 << 20;
        arena->base = new uint8_t[arena->capacity];
        Loaded l{str(name), "", scxml::Chart::create(*arena), nullptr};
        const char* why = nullptr;
        if (!l.chart->load(data(b), e - b, *arena, 0, hooks, &why)) { error(l.file + ": " + (why ? why : "?")); continue; }
        l.root = scxml::parse_xml(data(b), e - b, *arena, &why);
        l.name = l.chart->name();
        if (l.name + ".scxml" != l.file) error(l.file + ": name=\"" + l.name + "\" does not match the file name");
        loaded.push_back(l);
    }
    if (g_errors) return 1;
    int n = 0;
    for (uint64_t o = 0; binds && o < binds->size; o += 40, ++n) {
        const std::string mod = str(at<uint64_t>(binds->off + o)), st = str(at<uint64_t>(binds->off + o + 8)), ev = str(at<uint64_t>(binds->off + o + 16));
        const Loaded* l = nullptr;
        for (const auto& c : loaded) if (names::same_module(mod.c_str(), c.name.c_str())) l = &c;
        if (!l) { error("actions for \"" + mod + "\", but no chart has that name"); continue; }
        bool found = false;
        for (int i = 0; i < l->chart->state_count(); ++i) found |= l->chart->state_id(i) && st == l->chart->state_id(i);
        if (!found) error(l->file + ": no state \"" + st + "\"; its action would never run");
        else if (!ev.empty() && !has_event(l->root, st, ev)) error(l->file + ": state \"" + st + "\" has no transition for event \"" + ev + "\"; the action would never run");
    }
    for (const auto& l : loaded) check_invokes(l.root, loaded);
    if (g_errors) return 1;
    std::printf("%s: %zu chart(s), %d action(s) ok\n", g_name, loaded.size(), n);
}
