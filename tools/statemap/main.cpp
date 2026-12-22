// zeton-statemap — 從 kernel.elf 的 section 表產生 kernel.statemap
//
//   zeton-statemap <kernel.elf> -o <kernel.statemap> [--txt <表格.txt>]
//
// 讀取所有 .zeton.text.<mod>.<state>、.zeton.data.<mod>.<state>、.zeton.model.<mod> section，
// 輸出 state ↔ 位址範圍對照表（格式見 os/include/zeton/statemap.h），並印出可讀表格。
// 主機端工具：一般 C++17，不使用 freestanding 旗標。
#include <zeton/statemap.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iterator>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Elf64Ehdr {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};

struct Elf64Shdr {
    uint32_t name, type;
    uint64_t flags, addr, offset, size;
    uint32_t link, info;
    uint64_t addralign, entsize;
};

constexpr uint64_t SHF_WRITE = 1, SHF_ALLOC = 2, SHF_EXECINSTR = 4;
constexpr uint32_t SHT_NOBITS = 8;

[[noreturn]] void die(const std::string& msg) {
    std::cerr << "zeton-statemap: " << msg << "\n";
    std::exit(1);
}

bool validName(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

template <typename T>
T readAt(const std::vector<uint8_t>& buf, uint64_t off) {
    if (off + sizeof(T) > buf.size()) die("ELF 檔被截斷");
    T v;
    std::memcpy(&v, buf.data() + off, sizeof(T));
    return v;
}

struct Item {
    zeton::StatemapEntry e;
    std::string section;
    uint64_t flags;
};

} // namespace

int main(int argc, char** argv) {
    std::string in, out, txt;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) out = argv[++i];
        else if (a == "--txt" && i + 1 < argc) txt = argv[++i];
        else if (a == "-h" || a == "--help") {
            std::cout << "用法：zeton-statemap <kernel.elf> -o <kernel.statemap> [--txt <table.txt>]\n";
            return 0;
        } else if (in.empty()) in = a;
        else die("多餘的參數：" + a);
    }
    if (in.empty() || out.empty()) die("用法：zeton-statemap <kernel.elf> -o <kernel.statemap> [--txt <table.txt>]");

    std::ifstream f(in, std::ios::binary);
    if (!f) die("無法開啟 " + in);
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f)), {});

    auto eh = readAt<Elf64Ehdr>(buf, 0);
    if (std::memcmp(eh.ident, "\x7f" "ELF", 4) != 0) die(in + " 不是 ELF 檔");
    if (eh.ident[4] != 2 || eh.ident[5] != 1) die("只支援 ELF64 little-endian");
    if (eh.shoff == 0 || eh.shnum == 0) die("沒有 section 表（被 strip 了？）");
    if (eh.shentsize != sizeof(Elf64Shdr)) die("section header 大小不符");

    auto sh = [&](uint32_t i) { return readAt<Elf64Shdr>(buf, eh.shoff + uint64_t(i) * eh.shentsize); };
    const Elf64Shdr strtab = sh(eh.shstrndx);
    auto secName = [&](uint32_t off) {
        uint64_t p = strtab.offset + off;
        if (p >= buf.size()) die("section 名稱超出範圍");
        return std::string(reinterpret_cast<const char*>(buf.data() + p));
    };

    std::vector<Item> items;
    int warnings = 0;
    auto warn = [&](const std::string& m) { std::cerr << "警告：" << m << "\n"; ++warnings; };

    for (uint32_t i = 0; i < eh.shnum; ++i) {
        Elf64Shdr s = sh(i);
        std::string name = secName(s.name);
        zeton::StatemapKind kind;
        std::string rest;
        auto strip = [&](const char* prefix) {   // 長度跟著字首走，不寫死數字
            std::string p(prefix);
            if (name.rfind(p, 0) != 0) return false;
            rest = name.substr(p.size());
            return true;
        };
        if (strip(".zeton.text.")) kind = zeton::StatemapKind::Text;
        else if (strip(".zeton.data.")) kind = zeton::StatemapKind::Data;
        else if (strip(".zeton.model.")) kind = zeton::StatemapKind::Model;
        else continue;

        std::string mod = rest, st;
        if (kind != zeton::StatemapKind::Model) {
            auto dot = rest.find('.');
            if (dot == std::string::npos) { warn(name + "：缺少 state 名稱，略過"); continue; }
            mod = rest.substr(0, dot);
            st = rest.substr(dot + 1);
            if (!validName(st)) { warn(name + "：state 名稱只能用 [A-Za-z0-9_]，略過"); continue; }
        }
        if (!validName(mod)) { warn(name + "：模組名稱只能用 [A-Za-z0-9_]，略過"); continue; }
        if (mod.size() >= sizeof(zeton::StatemapEntry::module) || st.size() >= sizeof(zeton::StatemapEntry::state)) {
            warn(name + "：名稱太長，略過");
            continue;
        }
        if (!(s.flags & SHF_ALLOC)) { warn(name + "：沒有 alloc 旗標，不會被載入，略過"); continue; }
        if (kind == zeton::StatemapKind::Text && !(s.flags & SHF_EXECINSTR)) warn(name + "：程式 section 不可執行");
        if (kind != zeton::StatemapKind::Text && !(s.flags & SHF_WRITE)) warn(name + "：資料 section 不可寫（是 const 嗎？）");
        if (s.size == 0) continue;

        Item it{};
        it.e.start = s.addr;
        it.e.end = s.addr + s.size;
        it.e.kind = kind;
        std::strncpy(it.e.module, mod.c_str(), sizeof(it.e.module) - 1);
        std::strncpy(it.e.state, st.c_str(), sizeof(it.e.state) - 1);
        it.section = name;
        it.flags = s.flags;
        (void)SHT_NOBITS;
        items.push_back(it);
    }

    if (items.empty()) die(in + " 裡沒有任何 .zeton.text／data／model section（字首改了，或 state_section.h 沒用到）");

    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.e.start < b.e.start; });
    for (size_t i = 1; i < items.size(); ++i)
        if (items[i].e.start < items[i - 1].e.end) warn(items[i].section + " 與 " + items[i - 1].section + " 位址重疊");

    // 輸出二進位
    zeton::StatemapHeader hdr{zeton::kStatemapMagic, zeton::kStatemapVersion, static_cast<uint32_t>(items.size()),
                             sizeof(zeton::StatemapEntry)};
    std::ofstream o(out, std::ios::binary);
    if (!o) die("無法寫入 " + out);
    o.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    for (auto& it : items) o.write(reinterpret_cast<const char*>(&it.e), sizeof(it.e));
    if (!o) die("寫入 " + out + " 失敗");

    // 可讀表格
    std::ostringstream t;
    static const char* kinds[] = {"text", "data", "model"};
    t << "kind   module           state                    start               end                 size\n";
    for (auto& it : items) {
        char line[256];
        std::snprintf(line, sizeof(line), "%-6s %-16s %-24s 0x%016llx  0x%016llx  %llu\n", kinds[uint32_t(it.e.kind)],
                      it.e.module, it.e.state[0] ? it.e.state : "-", (unsigned long long)it.e.start,
                      (unsigned long long)it.e.end, (unsigned long long)(it.e.end - it.e.start));
        t << line;
    }
    std::cout << t.str() << items.size() << " 筆，" << warnings << " 個警告 → " << out << "\n";
    if (!txt.empty()) {
        std::ofstream tf(txt);
        tf << t.str();
    }
    return 0;
}
