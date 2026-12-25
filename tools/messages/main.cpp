// zeton-messages — 服務之間的 event 帶什麼資料：由定義產生 C++（設計：階段二 §4.2）
//   zeton-messages <messages.xml> --lock <messages.lock> [--extend <更多.xml>] -o <messages.h>
// messages.lock 進 git，記著已經有的欄位。和它比對：編號、型別、順序不能改，也不能刪，只能在最後面加；加了就把它更新。
//   event 從 xml 拿掉可以，但 lock 留著那一行：以後同名的還是要相容。改名（欄位的 name）不影響格式，可以。
// --extend：測試用。替已經有的 event 在最後面多加欄位（一支服務用新的定義、另一支用舊的），不看 lock
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <zeton/message.h>
#include <zeton/scxml/xml.h>
#include <zeton/service_abi.h>
#include <unistd.h>

using namespace zeton;

namespace {
struct Type { const char *name, *cpp, *id; unsigned size; };
constexpr Type kTypes[] = {{"u8", "uint8_t", "U8", 1}, {"u16", "uint16_t", "U16", 2}, {"u32", "uint32_t", "U32", 4}, {"u64", "uint64_t", "U64", 8}, {"i32", "int32_t", "I32", 4}, {"i64", "int64_t", "I64", 8}, {"bool", "bool", "Bool", 1}};
struct Field { std::string name; const Type* type; unsigned at; bool key; };
struct Message { std::string event, ident; std::vector<Field> fields; unsigned size = 0; };

int g_errors = 0;
void error(const std::string& s) { std::fprintf(stderr, "messages: error: %s\n", s.c_str()); ++g_errors; }
std::string read(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
bool word(const std::string& s) { return !s.empty() && !std::isdigit(uint8_t(s[0])) && std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum(uint8_t(c)) || c == '_'; }); }

void fields(Message& m, const scxml::XmlElement* e) {
    for (auto* f = e->first_child; f; f = f->next_sibling) {
        const char *id = scxml::xml_attr(f, "id"), *name = scxml::xml_attr(f, "name"), *type = scxml::xml_attr(f, "type"), *key = scxml::xml_attr(f, "key");
        const std::string want = std::to_string(m.fields.size() + 1);
        if (!id || want != id) { error(m.event + ": field ids must be 1, 2, 3… in order (expected " + want + ")"); return; }
        const Type* t = nullptr;
        for (const auto& k : kTypes) if (type && !std::strcmp(type, k.name)) t = &k;
        if (!t) { error(m.event + ": field " + want + " has no known type"); return; }
        if (!name || !word(name)) { error(m.event + ": field " + want + " has no usable name"); return; }
        for (const auto& o : m.fields) {
            if (o.name == name) error(m.event + ": two fields named " + name);
            if (o.key && key) error(m.event + ": only one field can be the key");
        }
        const unsigned at = (m.size + t->size - 1) / t->size * t->size; // 照自己的大小對齊
        m.fields.push_back({name, t, at, key && !std::strcmp(key, "1")});
        m.size = at + t->size;
    }
    if (m.size > svc::kBodyMax) error(m.event + ": " + std::to_string(m.size) + " bytes; at most 40 fit. Put big data in shared memory");
}
std::vector<Message> parse(const std::string& path, std::vector<Message> all, bool extend) {
    const std::string text = read(path);
    auto* arena = new scxml::Arena; // 名稱指在這裡面，工具結束才還
    arena->capacity = 4 << 20;
    arena->base = new uint8_t[arena->capacity];
    const char* why = nullptr;
    const auto* root = scxml::parse_xml(text.data(), text.size(), *arena, &why);
    if (!root) { error(path + ": " + (why ? why : "cannot read it")); return all; }
    for (auto* e = root->first_child; e; e = e->next_sibling) {
        const char* ev = scxml::xml_attr(e, "event");
        if (std::strcmp(scxml::xml_local(e->tag), "message") || !ev) { error(path + ": expected <message event=\"…\">"); continue; }
        Message m;
        m.event = ev;
        m.ident = ev;
        for (char& c : m.ident) if (c == '.' || c == '-') c = '_';
        auto old = std::find_if(all.begin(), all.end(), [&](const Message& o) { return o.event == ev; });
        if (extend) {
            if (old == all.end()) { error(m.event + ": nothing to extend"); continue; }
            const auto have = old->fields.size();
            fields(*old, e); // 編號從原來的後面接下去
            if (old->fields.size() == have) error(m.event + ": no new field");
            continue;
        }
        if (!word(m.ident) || m.event.size() > 47) error(m.event + ": not a usable event name (at most 47 letters)");
        if (svc::reserved(ev)) error(m.event + ": done, error and peer are reserved for a service's own results");
        for (const auto& o : all) if (o.ident == m.ident) error(m.event + ": the same as " + o.event + " in C++");
        fields(m, e);
        all.push_back(m);
    }
    return all;
}

// lock：一行一個 event，「disk.ready 1:u16:disk 2:u32:times」
using Lock = std::map<std::string, std::vector<std::string>>;
std::string type_of(const std::string& s) { const auto a = s.find(':'), b = s.find(':', a + 1); return s.substr(a + 1, b - a - 1); }
void check_lock(const std::string& path, const std::vector<Message>& all) {
    Lock lock;
    const std::string before = read(path);
    std::istringstream in(before);
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream l(line);
        std::string ev, f;
        l >> ev;
        auto& v = lock[ev];
        while (l >> f) v.push_back(f);
    }
    const std::string hint = "; only new fields at the end are allowed. Use a new event name instead (or restore messages.lock with git if this field was never pushed)";
    for (const auto& m : all) {
        const auto& was = lock[m.event];
        for (size_t i = 0; i < was.size(); ++i) {
            if (i >= m.fields.size()) { error(m.event + ": field " + std::to_string(i + 1) + " was removed" + hint); break; }
            if (type_of(was[i]) != m.fields[i].type->name) error(m.event + ": field " + std::to_string(i + 1) + " was " + type_of(was[i]) + ", now " + m.fields[i].type->name + hint);
        }
        auto& now = lock[m.event];
        now.clear();
        for (size_t i = 0; i < m.fields.size(); ++i) now.push_back(std::to_string(i + 1) + ":" + m.fields[i].type->name + ":" + m.fields[i].name);
    }
    if (g_errors) return;
    std::string out = "# 由 tools/messages 維護，不要手改；和 messages.xml 一起 commit。已經有的欄位不能改\n";
    for (const auto& [ev, v] : lock) {
        out += ev;
        for (const auto& f : v) out += " " + f;
        out += "\n";
    }
    if (out == before) return;
    const std::string tmp = path + "." + std::to_string(getpid()); // 好幾個架構可能同時在建置
    { std::ofstream o(tmp, std::ios::binary); o << out; }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) return error(path + ": cannot update it");
    std::printf("messages: updated %s, commit it together with messages.xml\n", path.c_str());
}

std::string generate(const std::vector<Message>& all) {
    std::ostringstream o;
    o << "// 由 tools/messages 從 include/zeton/messages.xml 產生，不要手改\n#pragma once\n#include <zeton/message.h>\n\nnamespace msg {\ntemplate <class... M> struct List {};\n";
    std::string with, defs;
    for (const auto& m : all) {
        o << "struct " << m.ident << " {\n";
        for (const auto& f : m.fields) o << "    " << f.type->cpp << " " << f.name << " = 0;\n";
        o << "    static constexpr const char* kName = \"" << m.event << "\";\n    static constexpr uint8_t kSize = " << m.size << ";\n";
        o << "    template <class S, class F> static void fields(S&" << (m.fields.empty() ? "" : " m") << ", F" << (m.fields.empty() ? "" : " f") << ") {";
        for (const auto& f : m.fields) o << " f(m." << f.name << ", " << f.at << ");";
        o << " }\n};\n";
        int key = -1;
        for (size_t i = 0; i < m.fields.size(); ++i) if (m.fields[i].key) key = int(i);
        if (m.fields.empty()) continue;
        with += (with.empty() ? "" : ", ") + m.ident;
        o << "inline constexpr zeton::svc::FieldDef k_" << m.ident << "[] = {";
        for (const auto& f : m.fields) o << "{\"" << f.name << "\", zeton::svc::FieldType::" << f.type->id << ", " << f.at << "}, ";
        o << "};\n";
        defs += "    {\"" + m.event + "\", k_" + m.ident + ", " + std::to_string(m.fields.size()) + ", " + std::to_string(key) + "},\n";
    }
    o << "\nusing WithFields = List<" << with << ">;\ninline constexpr zeton::svc::MessageDef kDefs[] = { // 有欄位的才在這裡\n" << defs << "};\n} // namespace msg\n";
    return o.str();
}
} // namespace

int main(int argc, char** argv) {
    std::string xml, lock, more, out;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        std::string* to = a == "--lock" ? &lock : a == "--extend" ? &more : a == "-o" ? &out : nullptr;
        if (!to) xml = a;
        else if (++i < argc) *to = argv[i];
    }
    if (xml.empty() || out.empty() || lock.empty() == more.empty()) { std::fprintf(stderr, "usage: zeton-messages messages.xml (--lock messages.lock | --extend more.xml) -o messages.h\n"); return 2; }
    auto all = parse(xml, {}, false);
    if (!more.empty()) all = parse(more, all, true);
    else if (!g_errors) check_lock(lock, all);
    if (g_errors) return 1;
    std::ofstream(out, std::ios::binary) << generate(all);
}
