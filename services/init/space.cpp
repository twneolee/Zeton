// Zeton z-init — 位址空間：對映、載入 ELF、共用的直譯器
#include "init.h"

extern "C" const uint8_t zi_lib_begin[], zi_lib_end[];
asm(".section .rodata.lib, \"a\"\n .balign 16\n .global zi_lib_begin\nzi_lib_begin:\n .incbin \"" ZI_LIB "\"\n .global zi_lib_end\nzi_lib_end:\n .previous\n");

namespace zeton::zi {

Space g_own;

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
struct Shdr {
    uint32_t name, type;
    uint64_t flags, addr, offset, size;
    uint32_t link, info;
    uint64_t align, entsize;
};
#if defined(__x86_64__)
constexpr uint16_t kMachine = 62;
#elif defined(__aarch64__)
constexpr uint16_t kMachine = 183;
#else
constexpr uint16_t kMachine = 243;
#endif
bool fail(const char* why) { g_why = why; return false; }
size_t lib_pages() { return (size_t(zi_lib_end - zi_lib_begin) + kPage - 1) / kPage; }

const Ehdr* header(Elf e) {
    auto* h = reinterpret_cast<const Ehdr*>(e.p);
    if (!e.p || e.size < sizeof(Ehdr) || *reinterpret_cast<const uint32_t*>(e.p) != 0x464C457F || h->ident[4] != 2 || h->ident[5] != 1) return fail("not a 64-bit ELF"), nullptr;
    if (h->machine != kMachine) return fail("for another CPU"), nullptr;
    return h;
}
} // namespace

bool make(const Space& s, Type t, unsigned bits, uint32_t slot) {
    return call(s.ut, Method::Retype, t, bits, kSelf, slot, 1) == Status::Ok || fail("out of memory");
}

bool map(Space& s, uint32_t frame, uint64_t va, uint8_t rights, uint64_t kind) {
    for (;;) {
        const Status r = call(s.space, Method::Map, frame, va, rights, kind);
        if (r == Status::Ok) {
            if (s.where && frame >= s.base && frame < s.base + kSlotsPer) s.where[frame - s.base] = uint32_t(va / kPage) + 1;
            return true;
        }
        if (r != Status::NoTable) return fail("cannot map a page");
        if (s.next >= s.end) return fail("out of slots");
        const uint32_t t = s.next++;
        if (!make(s, Type::PageTable, 0, t)) return false;
        if (call(s.space, Method::MapTable, t, va) != Status::Ok) return fail("cannot add a page table");
    }
}

bool map_copy(Space& s, uint32_t slot, uint32_t frame, uint64_t va, uint8_t rights, uint64_t kind) {
    if (!slot) {
        if (s.next >= s.end) return fail("out of slots");
        slot = s.next++;
    }
    return (call(kSelf, Method::Copy, slot, 0, frame) == Status::Ok || fail("cannot copy a page capability")) && map(s, slot, va, rights, kind);
}

// 切一頁、寫內容、對映過去。內容經由自己的暫存位址寫；放好之後自己這邊就拿掉
bool new_page(Space& s, uint64_t va, uint8_t rights, const uint8_t* data, size_t n, size_t at, uint32_t slot) {
    if (!slot) {
        if (s.next >= s.end) return fail("out of slots");
        slot = s.next++;
    }
    if (!make(s, Type::Frame, 12, slot)) return false;
    if (n) {
        if (!map(g_own, slot, kTempVa, R | W)) return false;
        memcpy(reinterpret_cast<uint8_t*>(kTempVa) + at, data, n);
        if (call(g_own.space, Method::Unmap, slot) != Status::Ok) return fail("cannot unmap");
    }
    return map(s, slot, va, rights);
}

// 只收：靜態、段落頁對齊、沒有同時可寫又可執行的段、全部在 [lo, hi) 裡面
static bool load_elf(Space* s, Elf e, uint64_t* entry, uint64_t lo, uint64_t hi, unsigned max_pages) {
    const Ehdr* h = header(e);
    if (!h) return false;
    if (h->type != 2 || h->phentsize != sizeof(Phdr)) return fail("not a static executable");
    if (h->phoff > e.size || h->phnum > 16 || uint64_t(h->phnum) * sizeof(Phdr) > e.size - h->phoff || (h->phoff & 7)) return fail("truncated");
    auto* ph = reinterpret_cast<const Phdr*>(e.p + h->phoff);
    unsigned pages = 0;
    bool entry_ok = false;
    for (int i = 0; i < h->phnum; ++i) {
        const Phdr& p = ph[i];
        if (p.type == 2 || p.type == 3) return fail("dynamically linked");
        if (p.type != 1 || !p.memsz) continue;
        if (p.filesz > p.memsz || p.offset > e.size || p.filesz > e.size - p.offset) return fail("truncated");
        if ((p.vaddr & (kPage - 1)) || p.vaddr < lo || p.vaddr >= hi || p.memsz > hi - p.vaddr) return fail("a segment is at a bad address");
        if ((p.flags & 3) == 3) return fail("a segment is writable and executable");
        if ((p.flags & 1) && h->entry >= p.vaddr && h->entry < p.vaddr + p.memsz) entry_ok = true;
        const uint8_t rights = R | (p.flags & 2 ? W : 0) | (p.flags & 1 ? X : 0);
        for (uint64_t o = 0; o < p.memsz; o += kPage) {
            if (++pages > max_pages) return fail("too big");
            const uint64_t n = o >= p.filesz ? 0 : p.filesz - o < kPage ? p.filesz - o : kPage;
            if (s && !new_page(*s, p.vaddr + o, rights, e.p + p.offset + o, n)) return false;
        }
    }
    *entry = h->entry;
    return entry_ok || fail("the entry point is not executable");
}

bool load_elf(Space& s, Elf e, uint64_t* entry, uint64_t lo, uint64_t hi, unsigned max_pages) { return load_elf(&s, e, entry, lo, hi, max_pages); }
bool check_elf(Elf e, unsigned max_pages) { uint64_t entry; return load_elf(nullptr, e, &entry, svc::kImageMin, svc::kStackTop - 0x200000, max_pages); }

const void* elf_section(Elf e, const char* name, uint64_t* size) {
    const Ehdr* h = header(e);
    if (!h || h->shentsize != sizeof(Shdr) || h->shoff > e.size || (h->shoff & 7) || uint64_t(h->shnum) * sizeof(Shdr) > e.size - h->shoff || h->shstrndx >= h->shnum) return nullptr;
    auto* sh = reinterpret_cast<const Shdr*>(e.p + h->shoff);
    const Shdr& str = sh[h->shstrndx];
    if (str.offset > e.size || str.size > e.size - str.offset || !str.size || e.p[str.offset + str.size - 1]) return nullptr;
    for (int i = 0; i < h->shnum; ++i) {
        if (sh[i].name >= str.size || !eq(reinterpret_cast<const char*>(e.p + str.offset + sh[i].name), name)) continue;
        if (sh[i].type == 8 || sh[i].offset > e.size || sh[i].size > e.size - sh[i].offset) return nullptr;
        *size = sh[i].size;
        return e.p + sh[i].offset;
    }
    return nullptr;
}

static const uint8_t* elf_at(Elf e, uint64_t va, uint64_t* left) { // 虛擬位址 → 檔案裡的內容，和後面還有幾個 byte
    const Ehdr* h = header(e);
    if (!h || h->phentsize != sizeof(Phdr) || h->phoff > e.size || (h->phoff & 7) || uint64_t(h->phnum) * sizeof(Phdr) > e.size - h->phoff) return nullptr;
    auto* ph = reinterpret_cast<const Phdr*>(e.p + h->phoff);
    for (int i = 0; i < h->phnum; ++i) {
        const Phdr& p = ph[i];
        if (p.type != 1 || p.offset > e.size || p.filesz > e.size - p.offset || va < p.vaddr || va - p.vaddr >= p.filesz) continue;
        *left = p.filesz - (va - p.vaddr);
        return e.p + p.offset + (va - p.vaddr);
    }
    return nullptr;
}
bool main_chart(Elf e, uint64_t* at, uint64_t* size) { // section zt_charts 的第一筆：檔名、開頭、結尾（虛擬位址）
    uint64_t n = 0, left = 0;
    auto* c = static_cast<const uint64_t*>(elf_section(e, "zt_charts", &n));
    if (!c || n < 24 || (uint64_t(c) & 7)) return false;
    const uint8_t* text = elf_at(e, c[1], &left);
    if (!text || c[2] < c[1] || c[2] - c[1] > left) return false;
    *at = uint64_t(text - e.p);
    *size = c[2] - c[1];
    return true;
}
const char* missing_state(Elf e, const scxml::Chart* chart) { // section zt_bindings：圖、state、事件（虛擬位址）、函式、種類。服務自己起來時也會查一次
    uint64_t n = 0;
    auto* b = static_cast<const uint64_t*>(elf_section(e, "zt_bindings", &n));
    if (uint64_t(b) & 7) return nullptr;
    auto text = [&](uint64_t va) -> const char* {
        uint64_t left = 0;
        auto* s = reinterpret_cast<const char*>(elf_at(e, va, &left));
        for (uint64_t i = 0; s && i < left; ++i) if (!s[i]) return s;
        return nullptr;
    };
    const auto& a = scxml::api();
    for (; b && n >= sizeof(zt::Binding); n -= sizeof(zt::Binding), b += sizeof(zt::Binding) / 8) {
        const char *module = text(b[0]), *state = text(b[1]);
        if (!module || !state || !names::same_module(module, a.name(chart))) continue;
        bool found = false;
        for (int i = 0; i < a.state_count(chart) && !found; ++i) found = a.state_id(chart, i) && eq(a.state_id(chart, i), state);
        if (!found) return state;
    }
    return nullptr;
}

// ---- 開機檔 ----
namespace {
const FileInfo* files() { return reinterpret_cast<const FileInfo*>(kInfoVa + (abi::kInitInfoPages - abi::kFilePages) * kPage); }
}
const uint8_t* file_data(const FileInfo* f) {
    if (const uint8_t* p = image_data(f)) return p;
    uint64_t va = kFilesVa;
    for (const FileInfo* i = files(); i != f; ++i) va += uint64_t(i->pages) * kPage;
    return reinterpret_cast<const uint8_t*>(va);
}
const FileInfo* find_file(const char* a, const char* b, const char* c) { // 名稱 = a + b + c
    for (uint32_t i = 0; i < abi::kMaxFiles && files()[i].name[0]; ++i) {
        const char* n = files()[i].name;
        bool ok = true;
        const char* const parts[] = {a, b, c};
        for (const char* part : parts)
            for (; *part && ok; ++part, ++n) ok = *n == *part;
        if (ok && !*n) return &files()[i];
    }
    return nullptr;
}

// ---- 共用的直譯器 ----
bool lib_create() {
    if (lib_pages() > kLibPages) return fail("the interpreter is too big");
    Space s{g_own.space, kSharedUt, 0, 0};
    const size_t size = size_t(zi_lib_end - zi_lib_begin);
    for (size_t i = 0; i < lib_pages(); ++i) {
        const uint32_t f = kLib + uint32_t(i);
        const size_t n = size - i * kPage < kPage ? size - i * kPage : kPage;
        if (!make(s, Type::Frame, 12, f) || !map(g_own, f, kTempVa, R | W)) return false;
        memcpy(reinterpret_cast<void*>(kTempVa), zi_lib_begin + i * kPage, n);
        if (call(g_own.space, Method::Unmap, f) != Status::Ok) return fail("cannot unmap"); // 之後沒有任何可寫的對映
    }
    return true;
}
bool map_lib(Space& s, uint32_t first_slot) { // 0 = 用 s 的下一格
    for (size_t i = 0; i < lib_pages(); ++i)
        if (!map_copy(s, first_slot ? first_slot + uint32_t(i) : 0, kLib + uint32_t(i), scxml::kSharedBase + i * kPage, R | X)) return false;
    return true;
}

bool space_init() {
    g_own = {kInstance[g_me].space, kInstance[g_me].ut, g_info->image_last + 1, instance_slots(g_me) + kSlotsPerInstance};
    uint64_t va = kFilesVa;
    for (uint32_t i = 0; i < abi::kMaxFiles && files()[i].name[0]; ++i)
        for (uint32_t p = 0; p < files()[i].pages; ++p, va += kPage)
            if (!map_copy(g_own, 0, files()[i].slot + p, va, R)) return false;
    return true;
}

} // namespace zeton::zi
