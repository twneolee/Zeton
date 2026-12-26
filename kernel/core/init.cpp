// Zeton — 啟動使用者空間的第一支程式 init（設計 §7.4、§10.1）
//
// 這個 ELF 載入器只用來啟動 init，只收：靜態、段落頁對齊、沒有同時可寫又可執行的段、全部在 kUserTop 以下。
// init 的每一塊記憶體都走一般的權能操作（retype、map）拿到，核心沒有替它開後門；
// 全部從一塊專用的 Untyped 切（第 8 格），以後備援 init 接手時撤銷那一格就能整個回收。
#include <zeton/aspace.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>
#include <zeton/thread.h>
#include <zeton/trace_out.h>

namespace zeton::init {

namespace {
using abi::Status, abi::Type;
using cap::CapSlot;

constexpr uint64_t kInfoVa = 0x100000;          // InitInfo
constexpr uint64_t kStackTop = 0x40000000, kStackPages = 16; // 下面那頁不對映
constexpr unsigned kOwnBits = 22;               // init 自己的物件：4 MB
constexpr uint32_t kImageFirst = abi::kSlotImage; // 頁表、程式、堆疊的權能放這裡起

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

CapSlot* at(uint64_t i) { return cap::slot(g_root.root_cnode, i); }
uint32_t g_next; // 下一個空格（kImageFirst 起）
const char* g_why;

// 會改權能的操作一次可能做不完；這裡關著中斷，但剛開機沒有東西要清，不會真的等
template <class F> bool ok(F&& f, const char* why) {
    Status s;
    do s = f(); while (s == Status::Again);
    if (s != Status::Ok) g_why = why;
    return s == Status::Ok;
}

bool make(Type t, unsigned bits, uint64_t slot) {
    return ok([&] { return cap::retype(at(abi::kSlotOwnUntyped), t, bits, g_root.root_cnode, slot, 1); }, "cannot create an object for init");
}

// 切一頁、對映到 va，缺頁表就補。回傳核心看得到的位址
uint8_t* map_page(uint64_t va, uint8_t rights, uint64_t slot = 0) {
    if (!slot) slot = g_next++;
    if (!make(Type::Frame, 12, slot)) return nullptr;
    for (;;) {
        uint64_t level;
        Status s = aspace::map_frame(at(abi::kSlotAddressSpace), at(slot), va, rights, abi::MapKind::Default, level);
        if (s == Status::Ok) return static_cast<uint8_t*>(mm::p2v(at(slot)->object));
        uint64_t t = g_next++;
        if (s != Status::NoTable || !make(Type::PageTable, 0, t) ||
            aspace::map_table(at(abi::kSlotAddressSpace), at(t), va, level) != Status::Ok) {
            g_why = "cannot map a page for init";
            return nullptr;
        }
    }
}

bool load_elf(const uint8_t* p, uint64_t size, uint64_t* entry) {
    auto bad = [](const char* w) { g_why = w; return false; };
    auto* e = reinterpret_cast<const Ehdr*>(p);
    if (size < sizeof(Ehdr) || *reinterpret_cast<const uint32_t*>(p) != 0x464C457F || e->ident[4] != 2 || e->ident[5] != 1) return bad("z-init.elf is not a 64-bit ELF");
#if defined(__x86_64__)
    constexpr uint16_t kMachine = 62;
#elif defined(__aarch64__)
    constexpr uint16_t kMachine = 183;
#else
    constexpr uint16_t kMachine = 243;
#endif
    if (e->machine != kMachine) return bad("z-init.elf is for another CPU");
    if (e->type != 2 || e->phentsize != sizeof(Phdr)) return bad("z-init.elf is not a static executable");
    if (e->phoff > size || e->phnum > 16 || uint64_t(e->phnum) * sizeof(Phdr) > size - e->phoff || (e->phoff & 7)) return bad("z-init.elf is truncated");
    auto* ph = reinterpret_cast<const Phdr*>(p + e->phoff);
    uint64_t pages = 0;
    bool entry_ok = false;
    for (int i = 0; i < e->phnum; ++i) {
        const Phdr& s = ph[i];
        if (s.type == 2 || s.type == 3) return bad("z-init.elf is dynamically linked");
        if (s.type != 1 || !s.memsz) continue;
        if (s.filesz > s.memsz || s.offset > size || s.filesz > size - s.offset) return bad("z-init.elf is truncated");
        if ((s.vaddr & (kPageSize - 1)) || s.vaddr < kInfoVa + 0x100000 || s.memsz > 1ull << kOwnBits || s.vaddr >= kStackTop - 0x200000 - s.memsz)
            return bad("z-init.elf has a segment at a bad address");
        if ((s.flags & 3) == 3) return bad("z-init.elf has a writable and executable segment");
        if ((s.flags & 1) && e->entry >= s.vaddr && e->entry < s.vaddr + s.memsz) entry_ok = true;
        const uint8_t rights = cap::kRead | (s.flags & 2 ? cap::kWrite : 0) | (s.flags & 1 ? cap::kExec : 0);
        for (uint64_t o = 0; o < s.memsz; o += kPageSize) {
            if (++pages > 800) return bad("z-init.elf is too big");
            uint8_t* d = map_page(s.vaddr + o, rights);
            if (!d) return false;
            for (uint64_t k = 0; k < kPageSize && o + k < s.filesz; ++k) d[k] = p[s.offset + o + k];
            if (s.flags & 1) arch::sync_icache(d, kPageSize); // 對映的時候還沒有內容
        }
    }
    *entry = e->entry;
    return entry_ok || bad("z-init.elf entry is not in an executable segment");
}

// 不是 RAM 的實體位址全部交出去：PCI 的 BAR 不會出現在韌體的記憶體地圖上。扣掉核心自己在用的裝置
uint32_t device_untypeds(const BootInfo& bi, uint32_t slot) {
    struct Range { uint64_t a, b; };
    static Range used[kMaxMemoryRegions + 8];
    uint32_t n = 0;
    auto add = [&](uint64_t a, uint64_t size) { if (size) used[n++] = {a & ~(kPageSize - 1), (a + size + kPageSize - 1) & ~(kPageSize - 1)}; };
    for (uint32_t i = 0; i < bi.memory_region_count; ++i) {
        const MemoryRegion& r = bi.memory[i];
        if (r.type == MemoryType::Usable || r.type == MemoryType::BootloaderReclaim || r.type == MemoryType::KernelImage ||
            r.type == MemoryType::BootModules || r.type == MemoryType::TraceDevice) add(r.base, r.pages * kPageSize);
    }
    const PlatformInfo& p = bi.platform;
    switch (p.irqchip) {
    case IrqChip::Apic: add(p.irqchip_base[0], 0x1000); add(p.irqchip_base[1], 0x1000); break;
    case IrqChip::GicV2: add(p.irqchip_base[0], 0x10000); add(p.irqchip_base[1], 0x10000); break;
    case IrqChip::GicV3: add(p.irqchip_base[0], 0x10000); add(p.irqchip_base[1], arch::irq_end() - p.irqchip_base[1]); break; // 只留真的有的：QEMU 的 virtio-mmio 就接在後面
    case IrqChip::Plic: add(p.irqchip_base[0], 0x4000000); break;
    default: break;
    }
    if (p.console == ConsoleKind::Mmio16550 || p.console == ConsoleKind::Pl011) add(p.console_base, 0x1000);
    for (uint32_t i = 1; i < n; ++i) // 插入排序
        for (uint32_t k = i; k && used[k].a < used[k - 1].a; --k) { Range t = used[k]; used[k] = used[k - 1]; used[k - 1] = t; }
    const uint64_t end = 1ull << 46;
    uint64_t cur = 0;
    for (uint32_t i = 0; i <= n; ++i) {
        uint64_t a = cur, b = i < n ? used[i].a : end;
        if (i < n && used[i].b > cur) cur = used[i].b;
        while (a < b && slot < abi::kSlotFixed) {
            unsigned bits = 12;
            while (bits < 46 && !(a & ((2ull << bits) - 1)) && (2ull << bits) <= b - a) ++bits;
            cap::put_root(at(slot++), Type::Untyped, a, bits, cap::kFlagDevice);
            a += 1ull << bits;
        }
    }
    return slot;
}
// z-init 用得到的開機檔：每頁一個 Frame 權能（唯讀就夠）。它自己決定要不要用、怎麼用
bool starts_with(const char* s, const char* prefix) { while (*prefix) if (*s++ != *prefix++) return false; return true; }
void give_files(const BootInfo& bi, uint32_t slot, uint8_t* const* pages_at) {
    auto put = [&](uint32_t i, const abi::FileInfo& f) { // 那幾頁實體上不連續，一筆可能跨頁
        for (uint32_t k = 0; k < sizeof f; ++k) { const uint32_t at = i * sizeof f + k; pages_at[at / kPageSize][at % kPageSize] = reinterpret_cast<const uint8_t*>(&f)[k]; }
    };
    uint32_t n = 0;
    for (uint32_t i = 0; i < bi.boot_module_count; ++i) {
        const BootModule& m = boot_module(bi, i);
        if (!starts_with(m.name, "services/") && !starts_with(m.name, "services.xml") && !starts_with(m.name, "z-init.elf")) continue;
        const uint64_t pages = (m.size + kPageSize - 1) / kPageSize;
        if (!pages || (m.base & (kPageSize - 1)) || n == abi::kMaxFiles || pages > abi::kSlotFilesEnd || slot + pages > abi::kSlotFilesEnd) {
            klog::puts("[root] WARNING: boot file ignored: ");
            klog::puts(m.name);
            klog::puts("\n");
            continue;
        }
        abi::FileInfo f{};
        for (int k = 0; k < 47 && m.name[k]; ++k) f.name[k] = m.name[k];
        f.size = m.size;
        f.phys = m.base;
        f.slot = slot;
        f.pages = uint32_t(pages);
        put(n++, f);
        for (uint64_t p = 0; p < pages; ++p) {
            cap::put_root(at(slot), Type::Frame, m.base + p * kPageSize, 12);
            at(slot++)->rights = cap::kRead | cap::kGrant;
        }
    }
    // DTB 也當成一個開機檔，給找裝置的服務看。loader 沒有替它留下來的（還在空的記憶體裡）就不給：內容可能已經被蓋掉
    uint64_t size = 0;
    for (uint32_t i = 0; i < bi.memory_region_count; ++i)
        if (const MemoryRegion& r = bi.memory[i]; r.type == MemoryType::BootModules && bi.dtb >= r.base && bi.dtb < r.base + r.pages * kPageSize) {
            const auto* p = static_cast<const uint8_t*>(mm::p2v(bi.dtb));
            size = uint64_t(p[4]) << 24 | uint64_t(p[5]) << 16 | uint64_t(p[6]) << 8 | p[7];
            if (size > r.base + r.pages * kPageSize - bi.dtb) size = 0;
        }
    const uint64_t pages = (size + kPageSize - 1) / kPageSize;
    if (!pages || pages > 64 || bi.dtb & (kPageSize - 1) || n == abi::kMaxFiles || slot + pages > abi::kSlotFilesEnd) return;
    abi::FileInfo f{};
    for (int k = 0; k < 4; ++k) f.name[k] = "dtb"[k];
    f.size = size;
    f.phys = bi.dtb;
    f.slot = slot;
    f.pages = uint32_t(pages);
    put(n, f);
    for (uint64_t p = 0; p < pages; ++p) {
        cap::put_root(at(slot), Type::Frame, bi.dtb + p * kPageSize, 12);
        at(slot++)->rights = cap::kRead | cap::kGrant;
    }
}
// 核心日誌、序列埠、trace 裝置：z-init 轉給 z-debugd。序列埠核心自己也留著，沒有人接手時照樣印
void give_debug(const BootInfo& bi, abi::InitInfo* info) {
    const uint64_t log = klog::share();
    for (uint32_t i = 0; i < abi::kKlogPages; ++i) {
        cap::put_root(at(abi::kSlotKlog + i), Type::Frame, log + i * kPageSize, 12);
        if (i) at(abi::kSlotKlog + i)->rights = cap::kRead | cap::kGrant;
    }
    if (arch::early_console_direct()) {
        const PlatformInfo& p = bi.platform;
        CapSlot* s = at(abi::kSlotConsole);
        if (p.console == ConsoleKind::Pc16550) {
            cap::put_root(s, Type::IoPort, p.console_base, 0);
            s->extra = p.console_base + 7;
        } else cap::put_root(s, Type::Frame, p.console_base & ~(kPageSize - 1), 12, cap::kFlagDevice);
        info->console_kind = uint32_t(p.console);
        info->console_base = p.console_base;
    }
    for (uint32_t i = 0; i < bi.memory_region_count; ++i)
        if (trace::enabled() && bi.memory[i].type == MemoryType::TraceDevice) {
            cap::put_root(at(abi::kSlotTrace), Type::Frame, bi.memory[i].base, 12, cap::kFlagDevice);
            info->trace = 1;
        }
}
} // namespace

const char* start(const BootInfo& bi, bool* missing) {
    const BootModule* file = nullptr;
    for (uint32_t i = 0; i < bi.boot_module_count; ++i) {
        const char *a = boot_module(bi, i).name, *b = "z-init.elf";
        while (*a && *a == *b) ++a, ++b;
        if (*a == *b) file = &boot_module(bi, i);
    }
    *missing = !file;
    if (!file) return "z-init.elf not found";
    if (!g_root.root_cnode) return "no root cnode";

    if (CapSlot* old = at(abi::kSlotOwnUntyped); old->type != Type::Null) { // degraded 裡再試一次：先收掉上一次做到一半的
        while (cap::revoke(old) == Status::Again) {}
        cap::drop(old);
        g_root.init_lost = 0;
    }
    // 挑夠大的裡面最小的一塊，切 4 MB 給 init 自己的物件
    uint32_t slot = abi::kSlotUntyped, own = 0;
    for (; at(slot)->type == Type::Untyped; ++slot)
        if (at(slot)->size_bits >= kOwnBits && (!own || at(slot)->size_bits < at(own)->size_bits)) own = slot;
    if (!own) return "no 4 MiB block of RAM for init";
    if (!ok([&] { return cap::retype(at(own), Type::Untyped, kOwnBits, g_root.root_cnode, abi::kSlotOwnUntyped, 1); }, "cannot reserve memory for init")) return g_why;
    g_next = kImageFirst;
    if (!make(Type::Thread, 0, abi::kSlotThread) || !make(Type::AddressSpace, 0, abi::kSlotAddressSpace)) return g_why;
    uint64_t entry = 0;
    if (!load_elf(static_cast<const uint8_t*>(mm::p2v(file->base)), file->size, &entry)) return g_why;
    for (uint64_t i = 1; i <= kStackPages; ++i)
        if (!map_page(kStackTop - i * kPageSize, cap::kRead | cap::kWrite)) return g_why;
    uint8_t* page[abi::kInitInfoPages]; // 實體上不一定連續，所以一筆一筆寫
    for (uint32_t i = 0; i < abi::kInitInfoPages; ++i)
        if (!(page[i] = map_page(kInfoVa + i * kPageSize, cap::kRead, i ? 0 : abi::kSlotInitInfo))) return g_why;

    cap::put_root(at(abi::kSlotIrqControl), Type::IrqControl, 0, 0);
    cap::put_root(at(abi::kSlotPower), Type::Power, 0, 0);
    at(abi::kSlotPower)->rights = cap::kWrite; // 沒有 G：也不能隨訊息送走
    if (bi.arch == 0) {
        cap::put_root(at(abi::kSlotIoPort), Type::IoPort, 0, 0);
        at(abi::kSlotIoPort)->extra = 0xFFFF;
    }
    const uint32_t end = device_untypeds(bi, slot), untyped_end = end;
    give_files(bi, abi::kSlotFiles, &page[abi::kInitInfoPages - abi::kFilePages]);
    static_assert(sizeof(abi::InitInfo) <= kPageSize && sizeof(abi::InitInfo) % sizeof(abi::UntypedInfo) == 0);
    auto* info = reinterpret_cast<abi::InitInfo*>(page[0]);
    info->magic = abi::kInitInfoMagic;
    info->version = 5;
    give_debug(bi, info);
    info->console_irq = bi.platform.console_irq;
    info->arch = bi.arch;
    info->log_boot = klog::collecting();
    info->clock_hz = bi.platform.clock_hz;
    info->acpi_rsdp = bi.acpi_rsdp;
    info->dtb = bi.dtb;
    if (!klog::collecting()) { // 收日誌的開機，畫面留給日誌
        info->fb_base = bi.framebuffer.base;
        info->fb_size = bi.framebuffer.size;
    }
    info->fb_width = bi.framebuffer.width;
    info->fb_height = bi.framebuffer.height;
    info->fb_stride = bi.framebuffer.pixels_per_line;
    info->fb_format = uint32_t(bi.framebuffer.format);
    info->free_first = end;
    info->free_last = abi::kSlotFixed - 1;
    info->image_first = kImageFirst;
    info->image_last = g_next - 1;
    for (uint32_t i = abi::kSlotUntyped; i < untyped_end && info->untyped_count < abi::kMaxUntyped; ++i) {
        uint64_t off = __builtin_offsetof(abi::InitInfo, untyped) + info->untyped_count++ * sizeof(abi::UntypedInfo);
        *reinterpret_cast<abi::UntypedInfo*>(page[off / kPageSize] + off % kPageSize) =
            {at(i)->object, i, at(i)->size_bits, uint8_t(at(i)->flags & cap::kFlagDevice), {}};
    }

    auto* t = reinterpret_cast<Thread*>(at(abi::kSlotThread)->object);
    if (!ok([&] { return thread::configure(t, g_root.root_cnode, at(abi::kSlotAddressSpace), nullptr); }, "cannot configure the init thread")) return g_why;
    t->prio = 63;
    if (!ok([&] { return thread::set_regs(t, entry, kStackTop, kInfoVa); }, "bad init entry")) return g_why;
    if (!ok([&] { return thread::resume(t); }, "cannot start init")) return g_why;
    return nullptr;
}

void lost() {
    if (!g_root.booted) return;
    g_root.init_lost = 0;
    klog::reclaim();
    klog::line("root", "z-init is gone");
#ifdef ZETON_RELEASE
    if (!klog::collecting()) arch::reboot(); // 收日誌的開機：下面會先收尾再重開
#endif
    klog::line("kern", "halted"); // 開發版：記憶體留著給人查
    klog::die();
}

} // namespace zeton::init
