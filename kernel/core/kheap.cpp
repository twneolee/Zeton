#include <zeton/kheap.h>

namespace zeton::kheap {

namespace {
alignas(16) uint8_t g_heap[1024 * 1024]; // .bss
scxml::Arena g_arena{g_heap, sizeof(g_heap), 0};
} // namespace

scxml::Arena& arena() { return g_arena; }

} // namespace zeton::kheap
