// Zeton — 正式頁表（說明見 zeton/mm.h）
//
// 分兩輪建，頁表頁才不會不夠用：
//   第一輪（還在暫時頁表上）：kernel 映像、主控台、一塊大的 RAM，頁表頁來自 .bss 的 g_pool。
//   切換後第二輪：其餘的 RAM，頁表頁從剛對映好的那塊 RAM 拿，機器再大也沒關係。
// ★ 切換以前不能配置任何 Usable 記憶體：x86 韌體的頁表、GDT 就放在標成 Usable 的地方；而且那時直接對映區還不存在。
#include <zeton/arch.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>

extern "C" char __kernel_start[], __rodata_start[], __rodata_end[], __kernel_end[], kernel_stack_guard[];

namespace zeton {
KernelRoot g_root;
}

namespace zeton::mm {

namespace {
constexpr int kPoolTables = 24;
alignas(4096) uint64_t g_pool[kPoolTables][512];
int g_pool_used = 0;
bool g_switched = false;
const char* g_error = nullptr;

uint64_t image_pa(const void* va) { return reinterpret_cast<uint64_t>(va) - kImageBase + g_root.kernel_phys; }
bool in_image(uint64_t va) { return va >= kImageBase && va < reinterpret_cast<uint64_t>(__kernel_end); }

uint64_t* table_va(uint64_t pa) { // 頁表頁的位址：.bss 的在 kernel 映像裡，其他在直接對映區
    uint64_t lo = g_root.kernel_phys, off = pa - lo;
    if (pa >= lo && off < uint64_t(__kernel_end - __kernel_start)) return reinterpret_cast<uint64_t*>(kImageBase + off);
    return static_cast<uint64_t*>(p2v(pa));
}

uint64_t alloc_table() { // 回傳清成 0 的一頁（實體位址）；0 = 沒有了
    if (!g_switched) {
        if (g_pool_used == kPoolTables) { g_error = "early page-table pool exhausted"; return 0; }
        return image_pa(g_pool[g_pool_used++]); // .bss，已經是 0
    }
    if (g_root.frame_next >= g_root.frame_hi) { g_error = "out of memory for page tables"; return 0; }
    uint64_t pa = g_root.frame_next;
    g_root.frame_next += kPageSize;
    auto* p = static_cast<uint64_t*>(p2v(pa));
    for (int i = 0; i < 512; ++i) p[i] = 0;
    return pa;
}

// 對映 [va, va+size)；全部要頁對齊。已經有一模一樣的對映就略過，不一樣是錯誤
bool map_range(uint64_t va, uint64_t pa, uint64_t size, Prot prot) {
    while (size) {
        int leaf = ((va | pa) & (kLargePage - 1)) == 0 && size >= kLargePage ? 1 : 0;
        uint64_t* t = table_va(g_root.page_root);
        for (int level = arch::kLevels - 1; level > leaf; --level) {
            Pte& e = t[table_index(va, level)];
            if (!arch::pte_present(e)) {
                uint64_t n = alloc_table();
                if (!n) return false;
                e = arch::make_table(n);
            } else if (arch::pte_is_leaf(e, level)) {
                g_error = "4K mapping inside an existing 2M page";
                return false;
            }
            t = table_va(arch::pte_pa(e));
        }
        Pte& e = t[table_index(va, leaf)];
        Pte want = arch::make_leaf(pa, leaf, prot);
        if (arch::pte_present(e) && e != want) {
            g_error = "conflicting mapping";
            return false;
        }
        e = want;
        uint64_t step = leaf ? kLargePage : kPageSize;
        va += step;
        pa += step;
        size -= step;
    }
    return true;
}

bool mapped_as_ram(MemoryType t) {
    return t == MemoryType::Usable || t == MemoryType::BootloaderReclaim || t == MemoryType::BootModules ||
           t == MemoryType::KernelImage || t == MemoryType::AcpiReclaim;
}

bool map_direct(uint64_t pa, uint64_t end) {
    if (end > arch::kDirectMax) end = arch::kDirectMax;
    if (pa >= end) return true;
    // kernel 的 .text、.rodata 在這裡也只能讀，不留可寫的別名
    uint64_t ro_lo = g_root.kernel_phys, ro_hi = image_pa(__rodata_end);
    auto part = [&](uint64_t a, uint64_t b, Prot p) { return a >= b || map_range(arch::kDirectBase + a, a, b - a, p); };
    auto min = [](uint64_t a, uint64_t b) { return a < b ? a : b; };
    auto max = [](uint64_t a, uint64_t b) { return a > b ? a : b; };
    if (!part(pa, min(end, ro_lo), kProtRW)) return false;
    if (!part(max(pa, ro_lo), min(end, ro_hi), kProtR)) return false;
    if (!part(max(pa, ro_hi), end, kProtRW)) return false;
    if (end > g_root.direct_end) g_root.direct_end = end;
    return true;
}

bool map_image() {
    auto at = [](const char* s) { return reinterpret_cast<uint64_t>(s); };
    uint64_t text = at(__kernel_start), ro = at(__rodata_start), rw = at(__rodata_end), end = (at(__kernel_end) + kPageSize - 1) & ~(kPageSize - 1);
    uint64_t guard = at(kernel_stack_guard); // 堆疊下面這頁不對映：堆疊爆掉會故障，不會默默蓋掉別的資料
    auto part = [](uint64_t a, uint64_t b, Prot p) { return map_range(a, a - kImageBase + g_root.kernel_phys, b - a, p); };
    return part(text, ro, kProtRX) && part(ro, rw, kProtR) && part(rw, guard, kProtRW) && part(guard + kPageSize, end, kProtRW);
}

// 最大的一塊 Usable（取 2 MiB 對齊的部分，最多 1 GiB）：第二輪的頁表頁從這裡拿
bool pick_chunk(const BootInfo& bi) {
    uint64_t best = 0, lo = 0;
    for (uint32_t i = 0; i < bi.memory_region_count; ++i) {
        const MemoryRegion& r = bi.memory[i];
        if (r.type != MemoryType::Usable) continue;
        uint64_t a = r.base < 0x100000 ? 0x100000 : r.base, b = r.base + r.pages * kPageSize; // 低 1 MiB 不用（x86 的 BIOS 資料）
        if (b > arch::kDirectMax) b = arch::kDirectMax;
        a = (a + kLargePage - 1) & ~(kLargePage - 1);
        b &= ~(kLargePage - 1);
        if (b > a && b - a > best) { best = b - a; lo = a; }
    }
    if (!best) return false;
    if (best > (1ull << 30)) best = 1ull << 30;
    g_root.frame_lo = g_root.frame_next = lo;
    g_root.frame_hi = lo + best;
    return true;
}
} // namespace

void* p2v(uint64_t pa) { return reinterpret_cast<void*>(arch::kDirectBase + pa); }
uint64_t v2p(const void* va) {
    uint64_t a = reinterpret_cast<uint64_t>(va);
    return in_image(a) ? image_pa(va) : a - arch::kDirectBase;
}
const BootInfo* boot() { return static_cast<const BootInfo*>(p2v(g_root.boot_info)); }
uint64_t frames_used() { return (g_root.frame_next - g_root.frame_lo) / kPageSize; }

void* map_mmio(uint64_t pa, uint64_t size, MemKind kind) {
    uint64_t lo = pa & ~(kPageSize - 1), hi = (pa + size + kPageSize - 1) & ~(kPageSize - 1);
    // 大的（framebuffer）讓虛擬、實體的 2 MiB 內位移相同，才能用大頁
    uint64_t va = g_root.mmio_next;
    if (hi - lo >= kLargePage) va = ((va + kLargePage - 1) & ~(kLargePage - 1)) + (lo & (kLargePage - 1));
    if (hi <= lo || va + (hi - lo) > kMmioBase + kMmioSize) return nullptr;
    if (!map_range(va, lo, hi - lo, Prot{true, false, false, kind})) return nullptr;
    g_root.mmio_next = va + (hi - lo) + kPageSize; // 中間空一頁，寫過頭會故障
    arch::tlb_sync_new();
    return reinterpret_cast<void*>(va + (pa - lo));
}

const char* init(const BootInfo* bi, uint64_t kernel_phys) {
    g_root = KernelRoot{};
    g_root.magic = kRootMagic;
    g_root.version = kRootVersion;
    g_root.size = sizeof(KernelRoot);
    g_root.kernel_phys = kernel_phys;
    g_root.boot_info = reinterpret_cast<uint64_t>(bi);
    g_root.mmio_next = kMmioBase;
    g_root.page_root = alloc_table();
    if (!pick_chunk(*bi)) return "no usable 2 MiB block of RAM";
    if (!map_image() || !map_direct(g_root.frame_lo, g_root.frame_hi)) return g_error;
    const uint64_t box = find_logbox(*bi), hz = bi->platform.clock_hz;
    if (box && !map_direct(box, box + kLogBoxBytes)) return g_error; // 換頁表的前後都要寫得進去
    void* console = nullptr;
    ConsoleKind k = bi->platform.console;
    if (k == ConsoleKind::Mmio16550 || k == ConsoleKind::Pl011) {
        console = map_mmio(bi->platform.console_base, 0x100);
        if (!console) return g_error;
    }

    zeton_arch_switch_root(g_root.page_root, kImageBase - kernel_phys);
    g_switched = true;
    if (console) arch::early_console_remap(console);
    if (box) klog::attach(static_cast<LogBox*>(p2v(box)), hz);

    // 第二輪。BootInfo 還沒對映：先對映它所在的頁才能讀記憶體地圖
    uint64_t info = g_root.boot_info & ~(kPageSize - 1), info_end = (g_root.boot_info + sizeof(BootInfo) + kPageSize - 1) & ~(kPageSize - 1);
    bool have = info >= g_root.frame_lo && info_end <= g_root.frame_hi;
    if (!have && !map_range(kMmioBase + kMmioSize - (info_end - info), info, info_end - info, kProtR)) return g_error;
    arch::tlb_sync_new();
    const BootInfo* b = have ? boot() : reinterpret_cast<const BootInfo*>(kMmioBase + kMmioSize - (info_end - info) + (g_root.boot_info - info));
    for (uint32_t i = 0; i < b->memory_region_count; ++i) {
        const MemoryRegion& r = b->memory[i];
        if (mapped_as_ram(r.type) && !map_direct(r.base, r.base + r.pages * kPageSize)) return g_error;
    }
    // 裝置視窗的頂層項目先全部建好：之後建使用者的位址空間時，核心半部的頂層項目抄一份，不能再增加
    uint64_t* top = table_va(g_root.page_root);
    for (unsigned i = table_index(kMmioBase, arch::kLevels - 1); i <= table_index(kMmioBase + kMmioSize - 1, arch::kLevels - 1); ++i) {
        Pte& e = top[i];
        if (arch::pte_present(e)) continue;
        uint64_t n = alloc_table();
        if (!n) return g_error;
        e = arch::make_table(n);
    }
    arch::tlb_sync_new();
    return nullptr;
}

namespace {
void walk(uint64_t pa, int level, uint64_t va, Audit& a) {
    ++a.tables;
    const uint64_t* t = table_va(pa);
    uint64_t span = kPageSize << (9 * level);
    for (int i = level == arch::kLevels - 1 ? 256 : 0; i < 512; ++i) {
        Pte e = t[i];
        if (!arch::pte_present(e)) continue;
        uint64_t v = va + uint64_t(i) * span;
        if (level == arch::kLevels - 1) v |= ~0ull << (12 + 9 * arch::kLevels - 1); // 符號延伸
        uint64_t p = arch::pte_pa(e);
        if (!arch::pte_is_leaf(e, level)) { walk(p, level - 1, v, a); continue; }
        bool w = arch::pte_writable(e), x = arch::pte_executable(e);
        if (w && x) ++a.bad;
        if (w && p + span > g_root.kernel_phys && p < image_pa(__rodata_end)) ++a.bad;
        if (v >= kImageBase) (x ? a.rx : w ? a.rw : a.ro) += span;
        else if (v >= kMmioBase) a.mmio += span;
        else a.direct += span;
    }
}
} // namespace

Audit audit() {
    Audit a;
    walk(g_root.page_root, arch::kLevels - 1, 0, a);
    return a;
}

} // namespace zeton::mm
