// 讀 zeton/msg/ 底下的 .proto：只認得我們准用的那一小部分 proto3（規則寫在 zeton/options.proto 最上面）。zeton-messages 和 zeton-scxml-check 共用
// 官方的 protoc 讀得懂同一份檔案；這裡看不懂的一律算錯，不會默默略過。
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <zeton/message.h>
#include <zeton/service_abi.h>

namespace proto {
// lock 裡的名稱、C++ 的型別、FieldType、幾個 byte
struct Type { const char *name, *cpp, *id; unsigned size; };
inline constexpr Type kU8{"u8", "uint8_t", "U8", 1}, kU16{"u16", "uint16_t", "U16", 2}, kU32{"u32", "uint32_t", "U32", 4}, kU64{"u64", "uint64_t", "U64", 8}, kI32{"i32", "int32_t", "I32", 4},
    kI64{"i64", "int64_t", "I64", 8}, kBool{"bool", "bool", "Bool", 1};
struct Enum { std::string package, name; std::vector<std::pair<std::string, unsigned>> values; };
enum class Kind { Plain, String, Repeated, Optional }; // 後三種只有請求和回覆可以用（zeton/rpc/）
struct Field { // list：第幾個 Enum。at：值在哪裡；extra：個數（u16）或「有沒有」（bool）在哪裡
    std::string name; const Type* type; unsigned at; bool key; int list = -1; Kind kind = Kind::Plain; unsigned max = 0, extra = 0;
    std::string lock() const { return kind == Kind::String ? "str" + std::to_string(max) : std::string(type->name) + (kind == Kind::Repeated ? "*" + std::to_string(max) : kind == Kind::Optional ? "?" : ""); }
};
struct Message {
    std::string package, name;
    std::vector<Field> fields;
    unsigned size = 0;
    std::string event() const { return package.empty() ? name : package + "." + name; }     // disk.ready
    std::string cpp() const { return package.empty() ? name : package + "::" + name; }      // disk::ready
    std::string ident() const { return package.empty() ? name : package + "_" + name; }     // disk_ready
};
struct Rpc { std::string package, name; int request = -1, reply = -1; }; // 第幾個 Message。編號就是在檔案裡的順序，從 1 算起
struct File { std::vector<Message> messages; std::vector<Enum> enums; std::vector<Rpc> rpcs; std::vector<std::string> errors; };

inline bool cpp_keyword(const std::string& s) {
    static const char* const words[] = {
        "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch", "char", "char16_t", "char32_t", "char8_t", "class", "co_await",
        "co_return", "co_yield", "compl", "concept", "const", "const_cast", "consteval", "constexpr", "constinit", "continue", "decltype", "default", "delete", "do", "double",
        "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace", "new",
        "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private", "protected", "public", "register", "reinterpret_cast", "requires", "return", "short",
        "signed", "sizeof", "static", "static_assert", "static_cast", "struct", "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid",
        "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq"};
    return std::any_of(std::begin(words), std::end(words), [&](const char* w) { return s == w; });
}

class Parser {
    struct Token { std::string s; int line; };
    std::vector<Token> t;
    size_t p = 0;
    std::string file, package;
    File& out;
    bool failed = false;
    const bool calls;             // 請求和回覆（zeton/rpc/），不是 event

    bool bad(const std::string& why) {
        if (!failed) out.errors.push_back(file + ":" + std::to_string(p < t.size() ? t[p].line : t.empty() ? 1 : t.back().line) + ": " + why);
        failed = true;
        return false;
    }
    const std::string& now() const { static const std::string end; return p < t.size() ? t[p].s : end; }
    bool take(const char* s) { if (now() != s) return false; ++p; return true; }
    bool need(const char* s) { return take(s) || bad(std::string("expected \"") + s + "\", found \"" + now() + "\""); }
    static bool word(const std::string& s) { return !s.empty() && (std::isalpha(uint8_t(s[0])) || s[0] == '_') && std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum(uint8_t(c)) || c == '_'; }); }
    static bool lower(const std::string& s) { return word(s) && std::isalpha(uint8_t(s[0])) && std::none_of(s.begin(), s.end(), [](char c) { return std::isupper(uint8_t(c)); }); }
    bool name(std::string& s, const char* what) {
        s = now();
        if (!lower(s)) return bad(std::string(what) + " \"" + s + "\": use small letters, digits and _");
        if (cpp_keyword(s)) return bad(std::string(what) + " \"" + s + "\" is a C++ keyword");
        ++p;
        return true;
    }
    bool number(unsigned& n) {
        const std::string& s = now();
        if (s.empty() || s.size() > 6 || !std::all_of(s.begin(), s.end(), [](char c) { return std::isdigit(uint8_t(c)); }) || (s.size() > 1 && s[0] == '0')) return bad("expected a number, found \"" + s + "\"");
        n = unsigned(std::stoul(s));
        ++p;
        return true;
    }
    bool split(const std::string& s) {
        int line = 1;
        for (size_t i = 0; i < s.size();) {
            const char c = s[i];
            if (c == '\n') { ++line; ++i; }
            else if (std::isspace(uint8_t(c))) ++i;
            else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') ++i; }
            else if (c == '"') {
                const size_t e = s.find_first_of("\"\n", i + 1);
                if (e == std::string::npos || s[e] != '"') { t.push_back({"\"", line}); p = t.size() - 1; return bad("a string without an end"); }
                t.push_back({s.substr(i, e + 1 - i), line});
                i = e + 1;
            } else if (std::isalnum(uint8_t(c)) || c == '_') {
                size_t e = i;
                while (e < s.size() && (std::isalnum(uint8_t(s[e])) || s[e] == '_')) ++e;
                t.push_back({s.substr(i, e - i), line});
                i = e;
            } else { t.push_back({std::string(1, c), line}); ++i; }
        }
        return true;
    }
    bool field(Message& m) {
        static constexpr struct { const char* proto; const Type* type; } plain[] = {{"uint32", &kU32}, {"uint64", &kU64}, {"int32", &kI32}, {"int64", &kI64}, {"bool", &kBool}};
        Field f{};
        if (calls && take("repeated")) f.kind = Kind::Repeated;
        else if (calls && take("optional")) f.kind = Kind::Optional;
        const std::string type = now();
        if (calls && type == "string") {
            if (f.kind != Kind::Plain) return bad("a repeated or optional string is not supported");
            f.kind = Kind::String;
            f.type = &kU8;
        }
        for (const auto& k : plain) if (type == k.proto) f.type = k.type;
        for (size_t i = 0; i < out.enums.size(); ++i) if (out.enums[i].package == package && out.enums[i].name == type) { f.list = int(i); f.type = &kU32; }
        if (!f.type) return bad("\"" + type + "\" cannot be used in an event: only uint32, uint64, int32, int64, bool and an enum of the same file");
        ++p;
        unsigned id = 0;
        if (!name(f.name, "field") || !need("=")) return false;
        const size_t want = m.fields.size() + 1;
        if (now() != std::to_string(want)) return bad(m.event() + ": field numbers must be 1, 2, 3… in order (expected " + std::to_string(want) + ")");
        if (!number(id)) return false;
        if (take("[")) {
            do {
                if (!need("(") || !need("zeton") || !need(".")) return false;
                if (take("key")) {
                    if (!need(")") || !need("=") || !need("true")) return false;
                    f.key = true;
                } else if (take("bits")) {
                    unsigned bits = 0;
                    if (!need(")") || !need("=") || !number(bits)) return false;
                    if ((bits != 8 && bits != 16) || (type != "uint32" && f.list < 0)) return bad("(zeton.bits) is 8 or 16, for uint32 and enum only");
                    f.type = bits == 8 ? &kU8 : &kU16;
                } else if (calls && take("max")) {
                    if (!need(")") || !need("=") || !number(f.max)) return false;
                    if ((f.kind != Kind::String && f.kind != Kind::Repeated) || !f.max || f.max > 4000) return bad("(zeton.max) is 1 to 4000, for string and repeated only");
                } else return bad("unknown option \"" + now() + "\"");
            } while (take(","));
            if (!need("]")) return false;
        }
        if (!need(";")) return false;
        if (f.list >= 0 && f.type != &kU8) return bad("an enum needs (zeton.bits) = 8");
        for (const auto& o : m.fields) {
            if (o.name == f.name) return bad(m.event() + ": two fields named " + f.name);
            if (o.key && f.key) return bad(m.event() + ": only one field can be the key");
        }
        auto place = [&](unsigned size, unsigned n) { const unsigned at = (m.size + size - 1) / size * size; m.size = at + size * n; return at; }; // 照自己的大小對齊
        if ((f.kind == Kind::String || f.kind == Kind::Repeated) && !f.max) return bad(m.event() + ": " + f.name + " needs (zeton.max)");
        if (f.kind == Kind::Repeated) f.extra = place(2, 1);
        if (f.kind == Kind::Optional) f.extra = place(1, 1);
        f.at = place(f.type->size, f.kind == Kind::String ? f.max + 1 : f.kind == Kind::Repeated ? f.max : 1);
        m.fields.push_back(f);
        if (calls) return m.size <= 4096 || bad(m.event() + ": " + std::to_string(m.size) + " bytes; at most one page (4096) fits");
        return m.size <= zeton::svc::kBodyMax || bad(m.event() + ": " + std::to_string(m.size) + " bytes; at most 40 fit. Put big data in shared memory");
    }
    bool message() {
        Message m;
        m.package = package;
        if (!name(m.name, "message") || !need("{")) return false;
        if (m.event().size() > 47) return bad(m.event() + ": not a usable event name (at most 47 letters)");
        if (zeton::svc::reserved(m.event().c_str())) return bad(m.event() + ": done, error and peer are reserved for a service's own results");
        while (!take("}")) if (!field(m)) return false;
        out.messages.push_back(m);
        return true;
    }
    // service blkd { rpc read(read_request) returns (read_reply); }
    bool service() {
        std::string s;
        if (!name(s, "service") || !need("{")) return false;
        if (s != package) return bad("service " + s + " must have the name of its package, " + package);
        while (!take("}")) {
            Rpc r;
            r.package = package;
            if (!need("rpc") || !name(r.name, "rpc")) return false;
            for (int* to : {&r.request, &r.reply}) {
                if (to == &r.reply && !need("returns")) return false;
                if (!need("(")) return false;
                for (size_t i = 0; i < out.messages.size(); ++i) if (out.messages[i].package == package && out.messages[i].name == now()) *to = int(i);
                if (*to < 0) return bad("\"" + now() + "\" is not a message above in this file");
                ++p;
                if (!need(")")) return false;
            }
            if (!need(";")) return false;
            for (const auto& o : out.rpcs) if (o.package == package && o.name == r.name) return bad(package + ": two rpcs named " + r.name);
            out.rpcs.push_back(r);
        }
        return true;
    }
    bool list() {
        Enum e;
        e.package = package;
        if (!name(e.name, "enum") || !need("{")) return false;
        std::string prefix = e.name + "_";
        for (char& c : prefix) c = char(std::toupper(uint8_t(c)));
        while (!take("}")) {
            const std::string v = now();
            unsigned n = 0;
            if (!word(v) || v.compare(0, prefix.size(), prefix)) return bad("the names in enum " + e.name + " must start with " + prefix);
            ++p;
            if (!need("=") || !number(n) || !need(";")) return false;
            if (e.values.empty() && (n || v != prefix + "UNSPECIFIED")) return bad("the first one in an enum must be " + prefix + "UNSPECIFIED = 0");
            if (n > 255) return bad("an enum value must fit in 8 bits");
            for (const auto& o : e.values) if (o.first == v || o.second == n) return bad(v + ": used twice in the enum");
            e.values.push_back({v, n});
        }
        if (e.values.empty()) return bad("an empty enum");
        out.enums.push_back(e);
        return true;
    }

  public:
    Parser(const std::filesystem::path& path, File& to, bool rpc = false) : file(path.filename().string()), out(to), calls(rpc) {
        std::ifstream f(path, std::ios::binary);
        if (!f) { bad("cannot read it"); return; }
        if (!split({std::istreambuf_iterator<char>(f), {}})) return;
        if (!need("syntax") || !need("=") || !need("\"proto3\"") || !need(";")) return;
        const std::string stem = path.stem().string();
        if (take("package")) {
            if (!name(package, "package") || !need(";")) return;
            if (package != stem) { bad("package " + package + " belongs in " + package + ".proto"); return; }
        } else if (stem != "test") { bad("expected \"package " + stem + ";\" (only test.proto has none)"); return; }
        while (p < t.size() && !failed) {
            if (take("import")) { if (need("\"zeton/options.proto\"")) need(";"); }
            else if (take("message")) message();
            else if (take("enum")) list();
            else if (calls && take("service")) service();
            else bad("\"" + now() + "\" is not allowed here: only import \"zeton/options.proto\", message and enum");
        }
    }
};

// 一個目錄裡的全部。順序固定：照檔名，沒有 package 的 test.proto 最後
inline File load(const std::string& dir, bool rpc = false) {
    File all;
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) if (e.path().extension() == ".proto") files.push_back(e.path());
    if (files.empty()) all.errors.push_back(dir + ": no .proto files");
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { const bool x = a.stem() == "test", y = b.stem() == "test"; return x != y ? y : a < b; });
    for (const auto& f : files) Parser(f, all, rpc);
    for (size_t i = 0; i < all.messages.size(); ++i)
        for (size_t k = 0; k < all.messages.size(); ++k) {
            const auto &a = all.messages[i], &b = all.messages[k];
            if (i < k && a.event() == b.event()) all.errors.push_back(a.event() + ": defined twice");
            if (a.package.empty() && a.name == b.package) all.errors.push_back(b.event() + ": " + a.name + " is already an event, so it cannot be a package too");
        }
    return all;
}
} // namespace proto
