// Zeton — 圖形頁：z-chart 寫、z-gfx 只能讀（階段二 §9.1）。只有方塊、框、箭頭、字，後面的蓋住前面的
// 兩份輪流寫，寫完才換過去，所以看不到畫一半的。讀的人不相信內容：個數先檢查，超出畫面的切掉，寫壞了也只是圖難看
#pragma once
#include <stdint.h>

namespace zeton::picture {

enum class Kind : uint8_t { Fill, Frame, Arrow, Text };  // Frame：2 點寬的框；Arrow：w = 方向（0 右、1 左、2 下），尖端在 x、y；Text：一段字，長的切成好幾個
enum class Color : uint8_t { Back, Panel, Line, Dim, Text, Good, GoodPanel, Warn, kCount };
struct Item {
    Kind kind;
    Color color;
    int16_t x, y;
    uint16_t w, h;
    uint8_t n;                                     // text 有幾個 byte（UTF-8，不會切在一個字中間）
    char text[21];
};
static_assert(sizeof(Item) == 32);
constexpr uint32_t kItems = 1023, kPages = 16;
struct Head { volatile uint32_t on, turn, count, top; uint32_t _pad[4]; }; // 只有第一份的 on、turn、top 有用。on：1 = 有人在畫（收掉時 z-init 清掉）；turn：寫好幾次了，現在看第 turn % 2 份；top：現在從哪一行開始（給 z-session 接著捲）
struct Side { Head head; Item item[kItems]; };
static_assert(sizeof(Side) == 32768);

} // namespace zeton::picture
