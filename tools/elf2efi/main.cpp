// zeton-elf2efi — 把 PIE ELF64 轉成 UEFI 應用程式（PE32+）
//
//   zeton-elf2efi <in.elf> -o <out.efi> [--subsystem 10]
//
// 為什麼需要：lld-link（PE/COFF 連結器）不支援 RISC-V，所以 BOOTRISCV64.EFI 先用 ld.lld 連結成 PIE ELF，
// 再由這個工具轉成 PE32+。x86_64、aarch64 也能用（目前它們直接用 lld-link）。
//
// 輸入要求（boot/uefi/efi-riscv64.ld 這樣連結）：
//   - ELF64、little-endian、ET_DYN（-pie），沒有外部符號
//   - 每個 PT_LOAD 從 4 KiB 邊界開始、位址 ≥ 0x1000（前 4 KiB 留給 PE 標頭）
//   - 動態重定位只有 R_*_RELATIVE（-pie --no-dynamic-linker、-fvisibility=hidden 的結果）
// 輸出：ImageBase = 0、SectionAlignment 0x1000、FileAlignment 0x200；
//   每個 PT_LOAD 一個 section（.text / .rdata / .data），R_*_RELATIVE 轉成 IMAGE_REL_BASED_DIR64 放在 .reloc。
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace {

struct Ehdr {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct Phdr {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
};
struct Dyn {
    int64_t tag;
    uint64_t val;
};
struct Rela {
    uint64_t offset, info;
    int64_t addend;
};

constexpr uint32_t PT_LOAD = 1, PT_DYNAMIC = 2;
constexpr uint32_t PF_X = 1, PF_W = 2;
constexpr int64_t DT_NULL = 0, DT_RELA = 7, DT_RELASZ = 8, DT_RELAENT = 9, DT_REL = 17, DT_RELR = 36, DT_JMPREL = 23;
constexpr uint64_t kPage = 0x1000, kFileAlign = 0x200, kHeaders = 0x400;

[[noreturn]] void die(const std::string& m) {
    std::cerr << "zeton-elf2efi: " << m << "\n";
    std::exit(1);
}

uint64_t align(uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); }

template <typename T>
T rd(const std::vector<uint8_t>& b, uint64_t off) {
    if (off + sizeof(T) > b.size()) die("讀取超出檔案範圍");
    T v;
    std::memcpy(&v, b.data() + off, sizeof(T));
    return v;
}

struct Out {
    std::vector<uint8_t> d;
    void at(uint64_t off, const void* p, size_t n) {
        if (d.size() < off + n) d.resize(off + n);
        std::memcpy(d.data() + off, p, n);
    }
    template <typename T>
    void put(uint64_t off, T v) { at(off, &v, sizeof v); }
};

struct Section {
    char name[8];
    uint64_t rva, vsize, raw_size, raw_off;
    uint32_t flags;
    const uint8_t* data;
};

} // namespace

int main(int argc, char** argv) {
    std::string in, out;
    uint16_t subsystem = 10; // EFI_APPLICATION
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) out = argv[++i];
        else if (a == "--subsystem" && i + 1 < argc) subsystem = uint16_t(std::strtoul(argv[++i], nullptr, 0));
        else if (in.empty()) in = a;
        else die("用法：zeton-elf2efi <in.elf> -o <out.efi> [--subsystem 10]");
    }
    if (in.empty() || out.empty()) die("用法：zeton-elf2efi <in.elf> -o <out.efi> [--subsystem 10]");

    std::ifstream f(in, std::ios::binary);
    if (!f) die("開不了 " + in);
    std::vector<uint8_t> elf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto eh = rd<Ehdr>(elf, 0);
    if (std::memcmp(eh.ident, "\x7f" "ELF", 4) != 0 || eh.ident[4] != 2 || eh.ident[5] != 1)
        die(in + " 不是 little-endian ELF64");
    if (eh.type != 3) die("需要 PIE（ET_DYN）：用 ld.lld -pie 連結");

    uint16_t machine;
    uint32_t rel_relative;
    switch (eh.machine) {
    case 62: machine = 0x8664; rel_relative = 8; break;      // R_X86_64_RELATIVE
    case 183: machine = 0xAA64; rel_relative = 1027; break;  // R_AARCH64_RELATIVE
    case 243: machine = 0x5064; rel_relative = 3; break;     // R_RISCV_RELATIVE
    default: die("不支援的 e_machine " + std::to_string(eh.machine));
    }

    // ---- 映像 ----
    std::vector<Phdr> loads;
    Phdr dyn{};
    bool has_dyn = false;
    for (uint16_t i = 0; i < eh.phnum; ++i) {
        auto ph = rd<Phdr>(elf, eh.phoff + uint64_t(i) * eh.phentsize);
        if (ph.type == PT_LOAD && ph.memsz) loads.push_back(ph);
        if (ph.type == PT_DYNAMIC) dyn = ph, has_dyn = true;
    }
    if (loads.empty()) die("沒有 PT_LOAD");
    uint64_t image_end = 0;
    for (auto& p : loads) {
        if (p.vaddr % kPage || p.vaddr < kPage) die("PT_LOAD 要從 4 KiB 邊界開始、位址 ≥ 0x1000（看 linker script）");
        if (p.offset + p.filesz > elf.size()) die("PT_LOAD 超出檔案");
        image_end = std::max(image_end, p.vaddr + p.memsz);
    }
    for (size_t i = 1; i < loads.size(); ++i)
        if (align(loads[i - 1].vaddr + loads[i - 1].memsz, kPage) > loads[i].vaddr) die("PT_LOAD 重疊或共用頁（每段要對齊到 4 KiB）");
    uint64_t size_of_image = align(image_end, kPage);
    std::vector<uint8_t> image(size_of_image, 0);
    for (auto& p : loads) std::memcpy(image.data() + p.vaddr, elf.data() + p.offset, p.filesz);

    // ---- 重定位：R_*_RELATIVE → DIR64 ----
    std::map<uint64_t, std::vector<uint16_t>> blocks; // 頁 RVA → 項目
    size_t nrel = 0;
    if (has_dyn) {
        uint64_t rela = 0, relasz = 0, relaent = sizeof(Rela);
        for (uint64_t off = dyn.offset; off + sizeof(Dyn) <= dyn.offset + dyn.filesz; off += sizeof(Dyn)) {
            auto d = rd<Dyn>(elf, off);
            if (d.tag == DT_NULL) break;
            if (d.tag == DT_RELA) rela = d.val;
            if (d.tag == DT_RELASZ) relasz = d.val;
            if (d.tag == DT_RELAENT) relaent = d.val;
            if (d.tag == DT_REL || d.tag == DT_RELR || d.tag == DT_JMPREL) die("只支援 RELA 重定位（不要用 -z pack-relative-relocs，也不能有 PLT）");
        }
        if (relaent != sizeof(Rela)) die("DT_RELAENT 不是 24");
        for (uint64_t i = 0; i < relasz / sizeof(Rela); ++i) {
            uint64_t at = rela + i * sizeof(Rela);
            if (at + sizeof(Rela) > image.size()) die(".rela.dyn 不在映像裡");
            Rela r;
            std::memcpy(&r, image.data() + at, sizeof r);
            uint32_t type = uint32_t(r.info);
            if (type == 0) continue; // R_*_NONE
            if (type != rel_relative)
                die("不支援的重定位型別 " + std::to_string(type) + "（只能有 RELATIVE：有外部符號？）");
            if (r.offset + 8 > image.size()) die("重定位位址超出映像");
            uint64_t v = uint64_t(r.addend); // ImageBase = 0：值就是 addend，載入時韌體再加上實際位址
            std::memcpy(image.data() + r.offset, &v, 8);
            blocks[r.offset & ~(kPage - 1)].push_back(uint16_t((10u << 12) | (r.offset & 0xFFF))); // IMAGE_REL_BASED_DIR64
            ++nrel;
        }
    }
    std::vector<uint8_t> reloc;
    if (blocks.empty()) blocks[0] = {}; // 保留一個空區塊：映像仍標成可重定位
    for (auto& [page, ents] : blocks) {
        if (ents.size() % 2) ents.push_back(0); // IMAGE_REL_BASED_ABSOLUTE 補齊到 4 bytes
        uint32_t hdr[2] = {uint32_t(page), uint32_t(8 + ents.size() * 2)};
        reloc.insert(reloc.end(), reinterpret_cast<uint8_t*>(hdr), reinterpret_cast<uint8_t*>(hdr) + 8);
        reloc.insert(reloc.end(), reinterpret_cast<uint8_t*>(ents.data()),
                     reinterpret_cast<uint8_t*>(ents.data()) + ents.size() * 2);
    }

    // ---- section ----
    std::vector<Section> secs;
    uint64_t raw = kHeaders, size_code = 0, size_data = 0, base_code = 0;
    for (auto& p : loads) {
        Section s{};
        const char* name = (p.flags & PF_X) ? ".text" : (p.flags & PF_W) ? ".data" : ".rdata";
        std::strncpy(s.name, name, 8);
        s.rva = p.vaddr;
        s.vsize = p.memsz;
        s.raw_size = align(p.filesz, kFileAlign);
        s.raw_off = s.raw_size ? raw : 0;
        s.data = image.data() + p.vaddr;
        s.flags = (p.flags & PF_X) ? 0x60000020u : (p.flags & PF_W) ? 0xC0000040u : 0x40000040u;
        raw += s.raw_size;
        if (p.flags & PF_X) {
            size_code += s.raw_size;
            if (!base_code) base_code = s.rva;
        } else {
            size_data += s.raw_size;
        }
        secs.push_back(s);
    }
    Section rs{};
    std::strncpy(rs.name, ".reloc", 8);
    rs.rva = size_of_image;
    rs.vsize = reloc.size();
    rs.raw_size = align(reloc.size(), kFileAlign);
    rs.raw_off = raw;
    rs.data = reloc.data();
    rs.flags = 0x42000040u; // INITIALIZED_DATA | DISCARDABLE | READ
    secs.push_back(rs);
    size_data += rs.raw_size;
    size_of_image += align(reloc.size(), kPage);
    if (0x40 + 4 + 20 + 240 + secs.size() * 40 > kHeaders) die("section 太多");

    // ---- 標頭 ----
    Out o;
    o.put<uint16_t>(0, 0x5A4D);           // "MZ"
    o.put<uint32_t>(0x3C, 0x40);          // e_lfanew
    o.at(0x40, "PE\0\0", 4);
    uint64_t c = 0x44;                    // COFF 檔頭
    o.put<uint16_t>(c + 0, machine);
    o.put<uint16_t>(c + 2, uint16_t(secs.size()));
    o.put<uint16_t>(c + 16, 240);         // SizeOfOptionalHeader（PE32+、16 個資料目錄）
    o.put<uint16_t>(c + 18, 0x0222);      // EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE | DEBUG_STRIPPED
    uint64_t op = c + 20;                 // 選用檔頭（PE32+）
    o.put<uint16_t>(op + 0, 0x20B);
    o.put<uint8_t>(op + 2, 14);
    o.put<uint32_t>(op + 4, uint32_t(size_code));
    o.put<uint32_t>(op + 8, uint32_t(size_data));
    o.put<uint32_t>(op + 16, uint32_t(eh.entry));
    o.put<uint32_t>(op + 20, uint32_t(base_code));
    o.put<uint64_t>(op + 24, 0);          // ImageBase
    o.put<uint32_t>(op + 32, uint32_t(kPage));
    o.put<uint32_t>(op + 36, uint32_t(kFileAlign));
    o.put<uint32_t>(op + 56, uint32_t(size_of_image));
    o.put<uint32_t>(op + 60, uint32_t(kHeaders));
    o.put<uint16_t>(op + 68, subsystem);
    o.put<uint64_t>(op + 72, 0x100000);   // SizeOfStackReserve
    o.put<uint64_t>(op + 80, 0x1000);
    o.put<uint64_t>(op + 88, 0x100000);
    o.put<uint64_t>(op + 96, 0x1000);
    o.put<uint32_t>(op + 108, 16);        // NumberOfRvaAndSizes
    o.put<uint32_t>(op + 112 + 5 * 8, uint32_t(rs.rva));          // 資料目錄 5：BaseReloc
    o.put<uint32_t>(op + 112 + 5 * 8 + 4, uint32_t(reloc.size()));
    uint64_t sh = op + 240;
    for (auto& s : secs) {
        o.at(sh, s.name, 8);
        o.put<uint32_t>(sh + 8, uint32_t(s.vsize));
        o.put<uint32_t>(sh + 12, uint32_t(s.rva));
        o.put<uint32_t>(sh + 16, uint32_t(s.raw_size));
        o.put<uint32_t>(sh + 20, uint32_t(s.raw_off));
        o.put<uint32_t>(sh + 36, s.flags);
        sh += 40;
    }
    o.d.resize(kHeaders, 0);
    for (auto& s : secs) {
        if (!s.raw_size) continue;
        o.d.resize(s.raw_off + s.raw_size, 0);
        uint64_t n = &s == &secs.back() ? reloc.size() : std::min<uint64_t>(s.raw_size, s.vsize);
        // 只複製檔案內容（filesz）；超過的部分（.bss）載入時由韌體補 0
        std::memcpy(o.d.data() + s.raw_off, s.data, n);
    }

    std::ofstream w(out, std::ios::binary);
    if (!w) die("寫不了 " + out);
    w.write(reinterpret_cast<const char*>(o.d.data()), std::streamsize(o.d.size()));
    std::printf("%s: %zu section(s), %zu relocation(s), image %llu bytes, entry 0x%llx\n", out.c_str(), secs.size() - 1,
                nrel, static_cast<unsigned long long>(size_of_image), static_cast<unsigned long long>(eh.entry));
    return 0;
}
