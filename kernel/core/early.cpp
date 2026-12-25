// Zeton — 暫時頁表：entry.S 在開分頁以前呼叫，讓 kernel 能跳到高位址
//
// ★ 這個檔案在「實體位址」執行，但 kernel 連結在高位址：只能用 PC 相對定址。
//   所以單獨用 -fpie 編譯（CMakeLists.txt），不能有全域指標初值、不能呼叫會用全域變數的函式。
//
// 只對映真的會用到的：kernel 映像（恆等＋高位址）、BootInfo、主控台。不多對映，免得 ARM 把裝置當成
// Normal 記憶體去推測讀取。全部可寫可執行；mm::init 建好正式頁表後就不用了。
#include <zeton/boot_info.h>
#include <zeton/logbox.h>
#include <zeton/paging.h>

using namespace zeton;

extern "C" __attribute__((visibility("hidden"))) char __kernel_start[], __kernel_end[];

namespace {
constexpr int kTables = 18; // 根 1 ＋ 高位址 2 ＋ 恆等對映最多 7 處 × 2 ＋ 1
alignas(4096) __attribute__((visibility("hidden"))) uint64_t g_early_tables[kTables][512];

struct Builder {
    int used = 1; // 第 0 張是根
    bool ok = true;
    void map(uint64_t va, uint64_t pa, Prot p) { // 一個 2 MiB 頁
        uint64_t* t = g_early_tables[0];
        for (int level = arch::kLevels - 1; level > 1; --level) {
            uint64_t& e = t[table_index(va, level)];
            if (!arch::pte_present(e)) {
                if (used == kTables) { ok = false; return; }
                e = arch::make_table(reinterpret_cast<uint64_t>(g_early_tables[used++]));
            }
            t = reinterpret_cast<uint64_t*>(arch::pte_pa(e));
        }
        t[table_index(va, 1)] = arch::make_leaf(pa, 1, p);
    }
};
} // namespace

// 回傳根頁表的實體位址；0 = 失敗。kphys：kernel 映像的實體起點（2 MiB 對齊）
extern "C" uint64_t zeton_early_map(const BootInfo* bi, uint64_t kphys, uint64_t kvirt) {
    constexpr Prot rwx{true, true, false, MemKind::Normal};
    if (kphys & (kLargePage - 1)) return 0;
    Builder b;
    uint64_t size = uint64_t(__kernel_end - __kernel_start);
    for (uint64_t o = 0; o < size; o += kLargePage) {
        b.map(kphys + o, kphys + o, rwx);
        b.map(kvirt + o, kphys + o, rwx);
    }
    uint64_t info = reinterpret_cast<uint64_t>(bi);
    const uint64_t ends[] = {info, info + sizeof(BootInfo) - 1};
    for (uint64_t a : ends) {
        a &= ~(kLargePage - 1);
        b.map(a, a, rwx);
    }
    if (bi->magic == kBootInfoMagic && bi->version == kBootInfoVersion &&
        (bi->platform.console == ConsoleKind::Mmio16550 || bi->platform.console == ConsoleKind::Pl011)) {
        uint64_t a = bi->platform.console_base & ~(kLargePage - 1);
        b.map(a, a, Prot{true, false, false, MemKind::Device});
    }
    if (bi->magic == kBootInfoMagic && bi->version == kBootInfoVersion)
        if (uint64_t box = find_logbox(*bi)) {
            b.map(box, box, rwx);
            const uint64_t fb = bi->framebuffer.base & ~(kLargePage - 1); // 收日誌的開機：kmain 的 mark 要畫
            if (fb) b.map(fb, fb, Prot{true, false, false, MemKind::WriteCombine});
        }
    return b.ok ? reinterpret_cast<uint64_t>(g_early_tables[0]) : 0;
}
