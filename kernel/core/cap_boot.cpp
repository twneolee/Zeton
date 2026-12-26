// Zeton — 開機時把剩下的 RAM 交出去：建一張權能表（之後給 init），每塊 RAM 變成一個 Untyped 權能
// 裝置的 Untyped、InitInfo 和其他格子在 init 啟動時放（設計 §7.4，S4）。
#include <zeton/cap.h>
#include <zeton/cap_boot.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>

namespace zeton::cap {

namespace {
constexpr unsigned kRootBits = 16;            // 65536 格，4 MB：z-init 替 64 支服務各留 256 格，兩隻 z-init 自己各 4096 格
constexpr uint64_t kSelf = 1, kFirst = 16;    // 設計 §7.4 的格子
constexpr uint64_t kKeepFrames = 64;          // 留給核心自己的頁表（之後還會對映裝置）

struct Carver {
    CapSlot* cnode;
    uint64_t next = kFirst, bytes = 0, lost = 0;

    // [a, b) 切成 2 的次方大小、對齊的塊
    void add(uint64_t a, uint64_t b) {
        while (a < b) {
            unsigned bits = kPageShift;
            while (bits < kMaxUntypedBits && !(a & ((2ull << bits) - 1)) && (2ull << bits) <= b - a) ++bits;
            if (CapSlot* s = slot(cnode, next)) {
                put_root(s, Type::Untyped, a, bits);
                ++next;
                bytes += 1ull << bits;
            } else lost += 1ull << bits; // 記憶體地圖非常碎才會放不下：少用一點沒關係，但要印出來
            a += 1ull << bits;
        }
    }
    static constexpr unsigned kPageShift = 12;
};
} // namespace

bool boot_init(const BootInfo& bi) {
    // 開機期配置器到此為止：留幾頁給核心，後面接權能表，其餘都交出去
    uint64_t hole_lo = g_root.frame_lo, table = g_root.frame_next + kKeepFrames * kPageSize, hole_hi = table + (sizeof(CapSlot) << kRootBits);
    if (hole_hi > g_root.frame_hi) return false;
    g_root.frame_hi = table;
    auto* first = static_cast<CapSlot*>(mm::p2v(table));
    for (uint64_t i = 0; i < 1ull << kRootBits; ++i) first[i] = CapSlot{};
    put_root(&first[kSelf], Type::CNode, reinterpret_cast<uint64_t>(first), kRootBits);
    g_root.root_cnode = &first[kSelf];

    Carver c{g_root.root_cnode};
    for (uint32_t i = 0; i < bi.memory_region_count; ++i) {
        const MemoryRegion& r = bi.memory[i];
        // 已經換掉韌體的頁表、GDT，BootloaderReclaim 也沒有人用了；BootModules（BootInfo、狀態圖原文）、KernelImage 留著
        if (r.type != MemoryType::Usable && r.type != MemoryType::BootloaderReclaim) continue;
        uint64_t a = r.base < 0x100000 ? 0x100000 : r.base, b = r.base + r.pages * kPageSize; // 低 1 MiB 不用
        if (b > g_root.direct_end) b = g_root.direct_end;
        if (a < hole_hi && b > hole_lo) { // 核心留的那段在這一區裡面
            if (a < hole_lo) c.add(a, hole_lo);
            if (b > hole_hi) c.add(hole_hi, b);
        } else c.add(a, b);
    }
    klog::puts("[cap] ");
    klog::dec(c.bytes >> 20);
    klog::puts(" MiB in ");
    klog::dec(c.next - kFirst);
    klog::puts(" untyped, root cnode ");
    klog::dec(1ull << kRootBits);
    klog::puts(" slots\n");
    if (c.lost) {
        klog::puts("[cap] WARNING: too many pieces, ignored KiB: ");
        klog::dec(c.lost >> 10);
        klog::puts("\n");
    }
    return c.next > kFirst;
}

} // namespace zeton::cap
