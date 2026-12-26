// zeton-scxml-check — 建置服務時比對狀態圖和程式（設計 §10.2）
//   zeton-scxml-check <服務.elf> [services.xml [zeton/msg 目錄]]
//   zeton-scxml-check --elf <kernel.elf 或 z-init.elf> [zeton/msg 目錄]   不是服務、但一樣用 ZT_CHART 和 class 寫的。test_* 是測試換圖時才有的 state，不查
//   zeton-scxml-check --table <執行檔> <圖.scxml>…   UEFI 程式（ZT_UEFI）：動作的名稱在執行檔裡另外有一段文字
// 圖和綁定都從 ELF 裡讀（section zt_charts、zt_bindings），所以檢查的就是真的會跑的那一份。
//   錯誤：圖讀不懂；綁了圖上沒有的圖、state、事件（那個動作永遠不會執行）；<invoke type="scxml"> 的 src 沒有放進程式
//   有給服務清單：圖上每個 <send target="#z-x">、<invoke type="zeton:service" src="z-x"> 都要在清單裡，不然執行時一定失敗
//   <send target="#z-init"> 只收 gfx.*（給 z-screen）、agent.*（給 z-fix）；z-init 自己的圖只能送給 #z-… 和 #_service、#_fix、#_asker
//   有給 zeton/msg 目錄：送到別的服務的 event 都要定義在裡面；有欄位的，那張圖的 class 要有 fill()（section zt_fills）；
//     前綴要是這張圖的 class（nicd.up 是 z-nicd 送的）。好幾支都能送的才用共同名稱，只有 cmd、disk、term；z-taiji 轉送 service.fault 也可以
//   提醒：什麼動作都沒綁、也沒有可執行內容的葉 state 不提醒——很多 state 本來就只是等事件
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "../messages/proto.h"
#include <zeton/names.h>
#include <zeton/scxml/chart.h>
#include <zeton/service_abi.h>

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
// services.xml，或一支後來才加的服務自己帶的那一筆 <service>
const scxml::XmlElement* entries(const scxml::XmlElement* list) { return std::strcmp(scxml::xml_local(list->tag), "service") ? list->first_child : list; }
// <services later="z-a z-b">：之後的步驟才做的服務，圖上可以先寫
bool later(const scxml::XmlElement* list, const char* name) {
    const char* all = scxml::xml_attr(list, "later");
    return all && (" " + std::string(all) + " ").find(" " + std::string(name) + " ") != std::string::npos;
}
// 清單裡這支服務有沒有 <tag to="x">
bool listed(const scxml::XmlElement* list, const std::string& service, const char* tag, const char* to) {
    for (auto* s = entries(list); s; s = s->next_sibling) {
        const char* n = scxml::xml_attr(s, "name");
        if (!n || service != n) continue;
        for (auto* c = s->first_child; c; c = c->next_sibling)
            if (const char* t = scxml::xml_attr(c, "to"); t && !std::strcmp(scxml::xml_local(c->tag), tag) && !std::strcmp(t, to)) return true;
    }
    return false;
}
bool has_terminal(const scxml::XmlElement* list, const std::string& service) {
    for (auto* s = entries(list); s; s = s->next_sibling)
        if (const char* n = scxml::xml_attr(s, "name"); n && service == n)
            for (auto* c = s->first_child; c; c = c->next_sibling) if (const char* as = scxml::xml_attr(c, "as"); as && !std::strcmp(as, "terminal")) return true;
    return false;
}
void check_list(const scxml::XmlElement* e, const scxml::XmlElement* list, const std::string& service) {
    for (auto* c = e->first_child; c; c = c->next_sibling) {
        const char *tag = scxml::xml_local(c->tag), *target = scxml::xml_attr(c, "target"), *type = scxml::xml_attr(c, "type"), *src = scxml::xml_attr(c, "src");
        const char* ev = scxml::xml_attr(c, "event");
        if (!std::strcmp(tag, "send") && target && !std::strncmp(target, "#z-", 3) && ev && svc::reserved(ev))
            error(std::string("<send event=\"") + ev + "\" target=\"" + target + "\">: done, error and peer are reserved for a service's own results");
        if (!std::strcmp(tag, "send") && target && !std::strcmp(target, "#z-init")) {
            if (!ev || (std::strncmp(ev, "gfx.", 4) && std::strncmp(ev, "agent.", 6))) error(std::string("<send event=\"") + (ev ? ev : "") + "\" target=\"#z-init\">: z-init only takes gfx.* and agent.*");
        } else if (!std::strcmp(tag, "send") && target && !std::strcmp(target, "#_terminal")) {
            if (!has_terminal(list, service)) error("<send target=\"#_terminal\">: services.xml has no <send … as=\"terminal\"/> for " + service);
        } else if (!std::strcmp(tag, "send") && target && !std::strncmp(target, "#z-", 3) && !later(list, target + 1) && !listed(list, service, "send", target + 1))
            error(std::string("<send target=\"") + target + "\">: services.xml has no <send to=\"" + (target + 1) + "\"/> for " + service);
        if (!std::strcmp(tag, "invoke") && type && !std::strcmp(type, "zeton:service") && src && !listed(list, service, "invoke", src))
            error(std::string("<invoke src=\"") + src + "\">: services.xml has no <invoke to=\"" + src + "\"/> for " + service);
        check_list(c, list, service);
    }
}
// z-init 自己的圖：對象寫錯了，執行時不會有人說
void check_init_sends(const scxml::XmlElement* e) {
    for (auto* c = e->first_child; c; c = c->next_sibling) {
        const char* t = scxml::xml_attr(c, "target");
        if (!std::strcmp(scxml::xml_local(c->tag), "send") && t && std::strncmp(t, "#z-", 3) && std::strcmp(t, "#_service") && std::strcmp(t, "#_fix") && std::strcmp(t, "#_asker"))
            error(std::string("<send target=\"") + t + "\">: unknown target");
        check_init_sends(c);
    }
}
// 跨服務的 <send>：event 要定義在 zeton/msg，前綴是這張圖的 class；有欄位的，class 要有 fill()
bool crosses(const scxml::XmlElement* root, const char* target, bool main) {
    if (!std::strncmp(target, "#z-", 3) || !std::strcmp(target, "#_init") || !std::strcmp(target, "#_peer") || !std::strcmp(target, "#_terminal") || !std::strcmp(target, "#_asker")) return true; // z-debugd → z-init；z-fix → 提案的那支
    if (!std::strcmp(target, "#_parent")) return main; // 子圖的 #_parent 是同一支服務的主圖
    auto remote = [&](auto& self, const scxml::XmlElement* e) -> bool {
        for (auto* c = e->first_child; c; c = c->next_sibling) {
            const char *id = scxml::xml_attr(c, "id"), *type = scxml::xml_attr(c, "type");
            if (!std::strcmp(scxml::xml_local(c->tag), "invoke") && id && type && !std::strcmp(type, "zeton:service") && !std::strncmp(target, "#_", 2) && !std::strcmp(target + 2, id)) return true;
            if (self(self, c)) return true;
        }
        return false;
    };
    return remote(remote, root);
}
void check_messages(const Loaded& l, const scxml::XmlElement* e, const proto::File& messages, bool main) {
    for (auto* c = e->first_child; c; c = c->next_sibling) {
        const char *t = scxml::xml_attr(c, "target"), *ev = scxml::xml_attr(c, "event");
        if (!std::strcmp(scxml::xml_local(c->tag), "send") && t && ev && crosses(l.root, t, main)) {
            const proto::Message* def = nullptr;
            for (const auto& m : messages.messages) if (m.event() == ev) def = &m;
            if (!def) error(l.file + ": <send event=\"" + ev + "\" target=\"" + t + "\">: zeton/msg/*.proto does not define it");
            else if (const std::string& p = def->package; !p.empty() && p != "cmd" && p != "disk" && p != "term" && !names::same_module(p.c_str(), l.name.c_str()) && !(l.name == "z-taiji" && !std::strcmp(ev, "service.fault")))
                error(l.file + ": <send event=\"" + ev + "\" target=\"" + t + "\">: the prefix must be the class of the chart that sends it");
            else if (!def->fields.empty()) {
                bool found = false;
                const Section* fills = find("zt_fills");
                for (uint64_t o = 0; fills && o < fills->size && !found; o += 24)
                    found = names::same_module(str(at<uint64_t>(fills->off + o)).c_str(), l.name.c_str()) && str(at<uint64_t>(fills->off + o + 8)) == ev;
                if (!found) error(l.file + ": <send event=\"" + ev + "\" target=\"" + t + "\">: the class needs a public void fill(msg::" + def->cpp() + "& m)");
            }
        }
        check_messages(l, c, messages, main);
    }
}
// event 名稱照點分段比對：寫 drain 的轉移也會收到 drain.cancel。同一張圖上兩個都有，多半是取錯名稱。
// 故意接一整類的（error.*、peer.up 接 peer.up.z-x、done）不算
void check_prefixes(const std::string& file, const scxml::XmlElement* root) {
    std::vector<std::string> all;
    auto collect = [&](auto& self, const scxml::XmlElement* e) -> void {
        for (auto* c = e->first_child; c; c = c->next_sibling) {
            if (const char* ev = scxml::xml_attr(c, "event"); ev && !std::strcmp(scxml::xml_local(c->tag), "transition")) {
                const std::string s = ev;
                for (size_t i = 0; (i = s.find_first_not_of(" \t\r\n", i)) != std::string::npos;) {
                    const size_t n = s.find_first_of(" \t\r\n", i);
                    const std::string one = s.substr(i, n == std::string::npos ? n : n - i);
                    i = n == std::string::npos ? s.size() : n;
                    if (one.find('*') == std::string::npos && !svc::reserved(one.c_str())) all.push_back(one);
                }
            }
            self(self, c);
        }
    };
    collect(collect, root);
    std::string told;
    for (const auto& a : all)
        for (const auto& b : all)
            if (b.size() > a.size() && !b.compare(0, a.size() + 1, a + ".") && told.find(" " + b + ">" + a + " ") == std::string::npos) {
                told += " " + b + ">" + a + " ";
                error(file + ": a transition for \"" + a + "\" also takes \"" + b + "\"; rename one of them");
            }
}
// state 名稱就是函式名稱，所以不能是 C++ 保留字
void check_names(const std::string& file, const scxml::Chart* chart) {
    for (int i = 0; i < chart->state_count(); ++i)
        if (const char* st = chart->state_id(i); st && proto::cpp_keyword(st)) error(file + ": state \"" + st + "\" is a C++ keyword; its action could not be written");
}
// 執行檔裡的 "ZT_STATES:<圖> <state> …;"：每個 state 圖上都要有。不管是 ELF 還是 PE
int check_table(int argc, char** argv) {
    g_name = argv[2];
    std::ifstream f(argv[2], std::ios::binary);
    const std::string bin{std::istreambuf_iterator<char>(f), {}}, mark = "ZT_STATES:";
    int lists = 0, states = 0;
    for (int i = 3; i < argc; ++i) {
        std::ifstream cf(argv[i], std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(cf), {}};
        scxml::Arena arena;
        std::vector<uint8_t> heap(1 << 20);
        arena.capacity = heap.size();
        arena.base = heap.data();
        static scxml::Hooks hooks;
        hooks.on_invoke = [](void*, int, const char*, const char*, const char*) {};
        auto* chart = scxml::Chart::create(arena);
        const char* why = nullptr;
        if (!chart->load(text.data(), text.size(), arena, 0, hooks, &why)) { error(std::string(argv[i]) + ": " + (why ? why : "?")); continue; }
        check_names(argv[i], chart);
        bool found = false;
        for (size_t at = 0; (at = bin.find(mark, at)) != std::string::npos; at += mark.size()) {
            const size_t end = bin.find(';', at);
            if (end == std::string::npos || end - at > 4096) continue;
            const std::string list = bin.substr(at + mark.size(), end - at - mark.size());
            size_t sp = list.find(' ');
            if (sp == std::string::npos || !names::same_module(list.substr(0, sp).c_str(), chart->name())) continue;
            if (!found) ++lists;
            found = true;
            for (size_t b = sp + 1; b < list.size();) {
                size_t n = list.find(' ', b);
                const std::string st = list.substr(b, n == std::string::npos ? n : n - b);
                b = n == std::string::npos ? list.size() : n + 1;
                bool ok = false;
                for (int s = 0; s < chart->state_count(); ++s) ok |= chart->state_id(s) && st == chart->state_id(s);
                if (!ok) error(std::string(argv[i]) + ": no state \"" + st + "\"; its action would never run");
                ++states;
            }
        }
        if (!found) error(std::string(argv[i]) + ": the program has no actions for it");
    }
    if (!g_errors) std::printf("%s: %d chart(s), %d action(s) ok\n", g_name, lists, states);
    return g_errors != 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 3 && !std::strcmp(argv[1], "--table")) return check_table(argc, argv);
    const bool bare = argc >= 3 && !std::strcmp(argv[1], "--elf");
    const char* messages = argc == 4 ? argv[3] : nullptr;
    if (bare) { argv[1] = argv[2]; argc = 2; }
    if (argc < 2 || argc > 4) { std::fprintf(stderr, "usage: zeton-scxml-check service.elf [services.xml [zeton/msg 目錄]]\n"); return 2; }
    if (argc == 4) argc = 3;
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
    if (!charts || !charts->size || (!bare && !find(".zeton.service"))) { error("not a Zeton service (no ZT_CHART or no service description)"); return 1; }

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
        check_names(l.file, l.chart);
        check_prefixes(l.file, l.root);
        loaded.push_back(l);
    }
    if (g_errors) return 1;
    int n = 0;
    for (uint64_t o = 0; binds && o < binds->size; o += 40, ++n) {
        const std::string mod = str(at<uint64_t>(binds->off + o)), st = str(at<uint64_t>(binds->off + o + 8)), ev = str(at<uint64_t>(binds->off + o + 16));
        if (bare && !st.compare(0, 5, "test_")) continue;
        const Loaded* l = nullptr;
        for (const auto& c : loaded) if (names::same_module(mod.c_str(), c.name.c_str())) l = &c;
        if (!l) { error("actions for \"" + mod + "\", but no chart has that name"); continue; }
        bool found = false;
        for (int i = 0; i < l->chart->state_count(); ++i) found |= l->chart->state_id(i) && st == l->chart->state_id(i);
        if (!found) error(l->file + ": no state \"" + st + "\"; its action would never run");
        else if (!ev.empty() && !has_event(l->root, st, ev)) error(l->file + ": state \"" + st + "\" has no transition for event \"" + ev + "\"; the action would never run");
    }
    for (const auto& l : loaded) check_invokes(l.root, loaded);
    if (bare) for (const auto& l : loaded) if (!std::strcmp(l.name.c_str(), "z-init")) for (const auto& k : loaded) check_init_sends(k.root);
    if (argc == 3) {
        std::ifstream lf(argv[2], std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(lf), {}};
        scxml::Arena arena;
        std::vector<uint8_t> heap(1 << 20);
        arena.capacity = heap.size();
        arena.base = heap.data();
        const char* why = nullptr;
        const auto* list = scxml::parse_xml(text.data(), text.size(), arena, &why);
        if (!list) error(std::string("services.xml: ") + (why ? why : "?"));
        else {
            const std::string service = g_file.data() + find(".zeton.service")->off + offsetof(svc::ServiceInfo, name); // 不一定和主圖同名
            for (const auto& l : loaded) check_list(l.root, list, service);
        }
    }
    if (messages) {
        const proto::File defs = proto::load(messages);
        for (const auto& e : defs.errors) error(e);
        if (defs.errors.empty()) for (size_t i = 0; i < loaded.size(); ++i) check_messages(loaded[i], loaded[i].root, defs, !bare && !i);
    }
    if (g_errors) return 1;
    std::printf("%s: %zu chart(s), %d action(s) ok\n", g_name, loaded.size(), n);
}
