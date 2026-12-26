// zeton-messages — 服務之間的 event 帶什麼資料：由定義產生 C++（設計：階段二 §4.2）
//   zeton-messages <zeton/msg 目錄> --lock <messages.lock> [或 --extend <目錄>] -o <messages.h>
// messages.lock 進 git，記著已經有的欄位。和它比對：編號、型別、順序不能改，也不能刪，只能在最後面加；加了就把它更新。
//   event 從定義拿掉可以，但 lock 留著那一行：以後同名的還是要相容。改名（欄位的 name）不影響格式，可以。
// --rpc：讀 zeton/rpc/（請求和回覆，Call 用的），產生 rpc.h。可以用 string、repeated、optional，要有 (zeton.max)
// --extend：測試用。那個目錄裡把已經有的 event 整個重寫一次，最後面多幾個欄位（一支服務用新的定義、另一支用舊的），不看 lock
#include "proto.h"
#include <cstdio>
#include <map>
#include <sstream>
#include <unistd.h>

using proto::Message;

namespace {
int g_errors = 0;
void error(const std::string& s) { std::fprintf(stderr, "messages: error: %s\n", s.c_str()); ++g_errors; }
std::string read(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
proto::File parse(const std::string& dir, bool rpc = false) {
    auto f = proto::load(dir, rpc);
    for (const auto& e : f.errors) error(e);
    return f;
}
void extend(std::vector<Message>& all, const std::string& dir) {
    for (const auto& m : parse(dir).messages) {
        auto old = std::find_if(all.begin(), all.end(), [&](const Message& o) { return o.event() == m.event(); });
        if (old == all.end()) { error(m.event() + ": nothing to extend"); continue; }
        if (m.fields.size() <= old->fields.size()) { error(m.event() + ": no new field"); continue; }
        for (size_t i = 0; i < old->fields.size(); ++i)
            if (old->fields[i].type != m.fields[i].type || old->fields[i].name != m.fields[i].name || old->fields[i].key != m.fields[i].key || m.fields[i].list >= 0) error(m.event() + ": field " + std::to_string(i + 1) + " is not the same as before");
        *old = m;
    }
}

// lock：一行一個 event，「disk.ready 1:u16:disk 2:u32:times」
using Lock = std::map<std::string, std::vector<std::string>>;
std::string type_of(const std::string& s) { const auto a = s.find(':'), b = s.find(':', a + 1); return s.substr(a + 1, b - a - 1); }
void check_lock(const std::string& path, const std::vector<Message>& all, const std::string& source, const std::vector<proto::Rpc>& rpcs = {}) {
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
        const auto& was = lock[m.event()];
        for (size_t i = 0; i < was.size(); ++i) {
            if (i >= m.fields.size()) { error(m.event() + ": field " + std::to_string(i + 1) + " was removed" + hint); break; }
            if (type_of(was[i]) != m.fields[i].lock()) error(m.event() + ": field " + std::to_string(i + 1) + " was " + type_of(was[i]) + ", now " + m.fields[i].lock() + hint);
        }
        auto& now = lock[m.event()];
        now.clear();
        for (size_t i = 0; i < m.fields.size(); ++i) now.push_back(std::to_string(i + 1) + ":" + m.fields[i].lock() + ":" + m.fields[i].name);
    }
    // rpc 的編號是它的順序：「rpc@blkd 1:read 2:write」
    std::map<std::string, std::vector<std::string>> order;
    for (const auto& r : rpcs) { auto& v = order["rpc@" + r.package]; v.push_back(std::to_string(v.size() + 1) + ":" + r.name); }
    for (auto& [who, v] : order) {
        const auto& was = lock[who];
        if (was.size() > v.size() || !std::equal(was.begin(), was.end(), v.begin())) error(who.substr(4) + ": the rpcs changed order or were removed" + hint);
        lock[who] = v;
    }
    if (g_errors) return;
    std::string out = "# 由 tools/messages 維護，不要手改；和 " + source + "/*.proto 一起 commit。已經有的欄位不能改\n";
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
    std::printf("messages: updated %s, commit it together with %s\n", path.c_str(), source.c_str());
}

std::string generate(const proto::File& f) {
    std::ostringstream o;
    o << "// 由 tools/messages 從 include/zeton/msg/*.proto 產生，不要手改\n#pragma once\n#include <zeton/message.h>\n\nnamespace msg {\ntemplate <class... M> struct List {};\n";
    for (const auto& e : f.enums) {
        o << "namespace " << e.package << " {\nenum " << e.name << " : uint8_t {";
        for (const auto& [n, v] : e.values) o << " " << n << " = " << v << ",";
        o << " };\n} // namespace " << e.package << "\ninline constexpr zeton::svc::EnumName e_" << e.package << "_" << e.name << "[] = {"; // 面板印的：不帶共同的開頭
        for (const auto& [n, v] : e.values) o << "{\"" << n.substr(e.name.size() + 1) << "\", " << v << "}, ";
        o << "{nullptr, 0}};\n";
    }
    std::string with, defs;
    for (const auto& m : f.messages) {
        if (!m.package.empty()) o << "namespace " << m.package << " {\n";
        o << "struct " << m.name << " {\n";
        for (const auto& k : m.fields) o << "    " << k.type->cpp << " " << k.name << " = 0;\n";
        o << "    static constexpr const char* kName = \"" << m.event() << "\";\n    static constexpr uint8_t kSize = " << m.size << ";\n";
        o << "    template <class S, class F> static void fields(S&" << (m.fields.empty() ? "" : " m") << ", F" << (m.fields.empty() ? "" : " f") << ") {";
        for (const auto& k : m.fields) o << " f(m." << k.name << ", " << k.at << ");";
        o << " }\n};\n";
        if (!m.package.empty()) o << "} // namespace " << m.package << "\n";
        if (m.fields.empty()) continue;
        int key = -1;
        for (size_t i = 0; i < m.fields.size(); ++i) if (m.fields[i].key) key = int(i);
        with += (with.empty() ? "" : ", ") + m.cpp();
        o << "inline constexpr zeton::svc::FieldDef k_" << m.ident() << "[] = {";
        for (const auto& k : m.fields) {
            o << "{\"" << k.name << "\", zeton::svc::FieldType::" << k.type->id << ", " << k.at << ", ";
            if (k.list < 0) o << "nullptr}, ";
            else o << "e_" << f.enums[size_t(k.list)].package << "_" << f.enums[size_t(k.list)].name << "}, ";
        }
        o << "};\n";
        defs += "    {\"" + m.event() + "\", k_" + m.ident() + ", " + std::to_string(m.fields.size()) + ", " + std::to_string(key) + "},\n";
    }
    o << "\nusing WithFields = List<" << with << ">;\ninline constexpr zeton::svc::MessageDef kDefs[] = { // 有欄位的才在這裡\n" << defs << "};\n} // namespace msg\n";
    return o.str();
}
// 請求和回覆：直接就是一個結構，放在兩邊共用的那一頁。收的一方抄出來以後叫 tidy()，長度和個數就一定在範圍裡
std::string generate_rpc(const proto::File& f) {
    std::ostringstream o;
    o << "// 由 tools/messages 從 include/zeton/rpc/*.proto 產生，不要手改\n#pragma once\n#include <stddef.h>\n#include <stdint.h>\n\nnamespace rpc {\n";
    for (const auto& e : f.enums) {
        o << "namespace " << e.package << " {\nenum " << e.name << " : uint8_t {";
        for (const auto& [n, v] : e.values) o << " " << n << " = " << v << ",";
        o << " };\n} // namespace " << e.package << "\n";
    }
    for (const auto& m : f.messages) {
        o << "namespace " << m.package << " {\nstruct " << m.name << " {\n";
        std::string tidy, same;
        for (const auto& k : m.fields) {
            const std::string n = std::to_string(k.max);
            if (k.kind == proto::Kind::Repeated) o << "    uint16_t " << k.name << "_count = 0;\n";
            if (k.kind == proto::Kind::Optional) o << "    bool has_" << k.name << " = false;\n";
            if (k.kind == proto::Kind::String) { o << "    char " << k.name << "[" << k.max + 1 << "] = {}; // 最多 " << n << " bytes，後面一定有一個 0\n"; tidy += " " + k.name + "[" + n + "] = 0;"; }
            else if (k.kind == proto::Kind::Repeated) { o << "    " << k.type->cpp << " " << k.name << "[" << n << "] = {};\n"; tidy += " if (" + k.name + "_count > " + n + ") " + k.name + "_count = " + n + ";"; }
            else o << "    " << k.type->cpp << " " << k.name << (k.type == &proto::kBool ? " = false;\n" : " = 0;\n");
            if (k.type == &proto::kBool && k.kind == proto::Kind::Plain) tidy += " " + k.name + " = reinterpret_cast<const uint8_t&>(" + k.name + ") != 0;";
            same += "static_assert(offsetof(" + m.name + ", " + k.name + ") == " + std::to_string(k.at) + ");\n";
        }
        o << "    static constexpr uint32_t kSize = " << m.size << ";\n";
        o << "    void tidy() {" << tidy << " }\n};\n" << same << "} // namespace " << m.package << "\n";
    }
    std::map<std::string, int> count;
    for (const auto& r : f.rpcs) {
        o << "namespace " << r.package << " {\nstruct " << r.name << " { using Request = " << f.messages[size_t(r.request)].name << "; using Reply = " << f.messages[size_t(r.reply)].name << "; static constexpr uint32_t kNumber = " << ++count[r.package]
          << "; static constexpr const char* kName = \"" << r.package << "." << r.name << "\"; };\n} // namespace " << r.package << "\n";
    }
    o << "} // namespace rpc\n";
    return o.str();
}
} // namespace

int main(int argc, char** argv) {
    std::string dir, lock, more, out;
    bool rpc = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--rpc") { rpc = true; continue; }
        std::string* to = a == "--lock" ? &lock : a == "--extend" ? &more : a == "-o" ? &out : nullptr;
        if (!to) dir = a;
        else if (++i < argc) *to = argv[i];
    }
    if (dir.empty() || out.empty() || lock.empty() == more.empty()) { std::fprintf(stderr, "usage: zeton-messages include/zeton/msg (--lock messages.lock | --extend directory) -o messages.h\n"); return 2; }
    if (rpc) {
        const auto f = parse(dir, true);
        if (!g_errors) check_lock(lock, f.messages, "zeton/rpc", f.rpcs);
        if (g_errors) return 1;
        std::ofstream(out, std::ios::binary) << generate_rpc(f);
        return 0;
    }
    auto all = parse(dir);
    if (!more.empty()) extend(all.messages, more);
    else if (!g_errors) check_lock(lock, all.messages, "zeton/msg");
    if (g_errors) return 1;
    std::ofstream(out, std::ios::binary) << generate(all);
}
