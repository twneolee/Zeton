// Zeton — charts.tbl：每一張圖，位置在建置時就排好（階段二 §9.1）
// 由 tools/charts 從 .scxml 產生，是一個開機檔（services/charts.tbl）；z-chart 用它，只換顏色、上下捲。
// 位移都從檔案開頭算；文字是 UTF-8、以 0 結尾。單位是點，字的大小固定：英文 9×18、中文 18×18
#pragma once
#include <stdint.h>

namespace zeton::flow {

constexpr uint64_t kMagic = 0x545241484354455Aull; // "ZETCHART"
constexpr uint32_t kVersion = 1;
constexpr int kW = 9, kH = 18;

constexpr uint64_t sum(const char* text, uint64_t n) { uint64_t h = 0xCBF29CE484222325ull; for (uint64_t i = 0; i < n; ++i) h = (h ^ uint8_t(text[i])) * 0x100000001B3ull; return h; } // FNV-1a：認是不是同一份，不防人動手腳

struct Header {
    uint64_t magic;
    uint32_t version, size;
    uint32_t charts, chart_count;                  // Chart[]
    uint32_t states, state_count;                  // State[]
    uint32_t items, item_count;                    // Item[]
    uint32_t text, _pad;                           // 到檔案結尾；最後一個 byte 是 0
};
struct Chart {
    char name[32];                                 // 圖的名稱（z-session）
    uint64_t sum;                                  // .scxml 原文的檢查碼：和正在跑的不一樣就是圖換過了，位置不能用
    uint32_t state, state_count, item, item_count;
    int32_t width, height;
};
struct State {
    char id[32];
    int32_t y, height;                             // 捲到看得見用的
    int32_t parent;                                // 這張圖的第幾個；-1 = 最外面
    uint32_t _pad;
};
enum class Kind : uint8_t { Box, Frame, Name, Note, Line, Arrow, Label }; // Box：state 的方塊；Frame：包著別的 state 的框；Line、Arrow、Label：轉移，state = 從哪裡出發
struct Item {
    Kind kind;
    uint8_t dir;                                   // Arrow：0 往右、1 往左、2 往下
    uint16_t state;                                // 這張圖的第幾個 state
    int16_t x, y, w, h;
    uint32_t text;                                 // 從 Header::text 算；Name、Note、Label 才有
};
static_assert(sizeof(Header) == 48 && sizeof(Chart) == 64 && sizeof(State) == 48 && sizeof(Item) == 16);

} // namespace zeton::flow
