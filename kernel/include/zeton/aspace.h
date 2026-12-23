// Zeton — 使用者的位址空間（設計 §5）
//
// AddressSpace 物件就是一張頂層頁表（4 KB），中間層的 PageTable、被對映的 Frame 都由使用者空間提供。
// 每個位址空間有一個編號（1–1023，也是硬體的 ASID）和世代；Frame、PageTable 的權能記著自己對映在哪個編號，
// 位址空間銷毀後編號會重發，世代不同就知道那是舊的。
// 頁表項目的格式在 arch_pte.h，這裡不碰硬體暫存器，主機端可以測（test/host/aspace_test.cpp）。
#pragma once
#include <zeton/cap.h>

namespace zeton::aspace {

using cap::CapSlot;
using cap::Status;

constexpr uint32_t kIds = 1024, kIdMask = kIds - 1;
struct Entry {
    uint64_t root;      // 頂層頁表的實體位址；0 = 沒人用
    uint32_t gen, _pad;
};

inline uint32_t ref_of(const CapSlot& as) { return uint32_t(as.extra); } // 編號＋世代

bool can_create(uint64_t count);
void create(CapSlot* s);
void destroy(const CapSlot& c);
void removed(const CapSlot& c);         // Frame、PageTable 的權能沒了

// level：成功時裝在第幾層；NoTable 時缺第幾層
Status map_table(CapSlot* as, CapSlot* table, uint64_t va, uint64_t& level);
Status map_frame(CapSlot* as, CapSlot* frame, uint64_t va, uint8_t rights, abi::MapKind kind, uint64_t& level);
Status unmap(CapSlot* s);

void activate(const CapSlot* as);       // nullptr = 只有核心
uint64_t translate(const CapSlot* as, uint64_t va); // 測試、除錯用；沒有對映回傳 ~0

} // namespace zeton::aspace
