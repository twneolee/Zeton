// Zeton — states.tbl：每支服務主圖的 state、縮排和中文說明，加上說明用到的中文字點陣（階段二 §9.1）
// 由 tools/states 在建置時從 .scxml 產生，是一個開機檔（services/states.tbl）；看板用它畫「現在在哪個 state」。
// 位移都從檔案開頭算；文字是 UTF-8、以 0 結尾
#pragma once
#include <stdint.h>

namespace zeton::states {

constexpr uint64_t kMagic = 0x534554415453545Aull; // "ZTSTATES"
constexpr uint32_t kVersion = 1;
constexpr int kWideW = 18, kWideH = 18;            // 中文字：兩個 ASCII 寬，同高
constexpr uint32_t kGlyphBytes = kWideW * kWideH / 4; // 每點 2 位元（0–3），低位元在前

struct Header {
    uint64_t magic;
    uint32_t version, size;
    uint32_t charts, chart_count;                  // Chart[]
    uint32_t states, state_count;                  // State[]
    uint32_t codes, bits, glyph_count, _pad;       // uint16_t[]（由小到大）、每字 kGlyphBytes
};
struct Chart {
    char name[32];                                 // 服務名稱（z-watcher 一張圖給兩支服務用，所以不是圖的名稱）
    uint32_t first, count;
};
struct State {
    char id[32];
    uint32_t note;                                 // 說明的位移，0 = 沒有
    uint32_t depth;                                // 包在幾層裡面
};
static_assert(sizeof(Header) == 48 && sizeof(Chart) == 40 && sizeof(State) == 40);

} // namespace zeton::states
