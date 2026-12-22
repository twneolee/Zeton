// Zeton — kernel.statemap 檔案格式（tools/statemap 產生，kernel 讀取）
// 小端序，全部 8-byte 對齊：
//   StatemapHeader
//   StatemapEntry[count]
#pragma once
#include <stdint.h>

namespace zeton {

constexpr uint32_t kStatemapMagic = 0x4D54535A; // "ZSTM"（位元組順序：Z S T M）
constexpr uint32_t kStatemapVersion = 1;

enum class StatemapKind : uint32_t {
    Text = 0,   // .zeton.text.<module>.<state>
    Data = 1,   // .zeton.data.<module>.<state>
    Model = 2,  // .zeton.model.<module>（state 為空字串）
};

struct StatemapHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t entry_size;   // sizeof(StatemapEntry)，供日後擴充
};

struct StatemapEntry {
    uint64_t start;        // 位址（含）
    uint64_t end;          // 位址（不含）
    StatemapKind kind;
    uint32_t _pad;
    char module[32];
    char state[48];
};

static_assert(sizeof(StatemapHeader) == 16);
static_assert(sizeof(StatemapEntry) == 104);

} // namespace zeton
