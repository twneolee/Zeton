// Zeton — state 位址查詢
// 之後的例外處理會呼叫 find(PC) / find(存取位址)，把故障歸到「模組.state」再回報給 AI supervisor。
#include <zeton/klog.h>
#include <zeton/statemap_lookup.h>

namespace zeton::statemap {

namespace {
const StatemapEntry* g_entries = nullptr;
uint32_t g_count = 0;

bool nameIs(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
} // namespace

bool init(const BootInfo& bi) {
    g_entries = nullptr;
    g_count = 0;
    for (uint32_t i = 0; i < bi.boot_module_count; ++i) {
        const BootModule& m = bi.modules[i];
        if (!nameIs(m.name, "kernel.statemap")) continue;
        if (m.size < sizeof(StatemapHeader)) return false;
        auto* h = reinterpret_cast<const StatemapHeader*>(m.base);
        if (h->magic != kStatemapMagic || h->version != kStatemapVersion || h->entry_size != sizeof(StatemapEntry))
            return false;
        if (sizeof(StatemapHeader) + uint64_t(h->count) * sizeof(StatemapEntry) > m.size) return false;
        g_entries = reinterpret_cast<const StatemapEntry*>(m.base + sizeof(StatemapHeader));
        g_count = h->count;
        return true;
    }
    return false;
}

uint32_t count() { return g_count; }

const StatemapEntry* entry(uint32_t index) { return index < g_count ? &g_entries[index] : nullptr; }

// 表依 start 排序 → 二分搜尋
const StatemapEntry* find(uint64_t addr) {
    uint32_t lo = 0, hi = g_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (g_entries[mid].start <= addr) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return nullptr;
    const StatemapEntry& e = g_entries[lo - 1];
    return addr < e.end ? &e : nullptr;
}

void describe(uint64_t addr) {
    static const char* kinds[] = {"text", "data", "model"};
    klog::hex(addr);
    const StatemapEntry* e = find(addr);
    if (!e) { klog::puts(" -> (not in any state section)\n"); return; }
    klog::puts(" -> ");
    klog::puts(e->module);
    if (e->state[0]) { klog::puts("."); klog::puts(e->state); }
    klog::puts(" (");
    klog::puts(kinds[uint32_t(e->kind) < 3 ? uint32_t(e->kind) : 0]);
    klog::puts(") +");
    klog::hex(addr - e->start);
    klog::puts("\n");
}

} // namespace zeton::statemap
