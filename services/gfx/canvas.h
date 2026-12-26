// z-gfx 的 class canvas：畫 z-chart 寫的圖形頁（方塊、框、箭頭、字，zeton/picture.h）。不是圖，也不送 event
//
// 圖佔看板的位置，最下面留 4 行給命令列。一條一條做：先在自己的記憶體裡把那一條畫好，和上次一樣就不寫。所以不會閃，只有變的地方才寫進畫面。
#pragma once
#include "../../libs/text/text.h"
#include <zeton/picture.h>
#include <zeton/service_abi.h>

class canvas {
    static constexpr uint32_t kDots = 64 << 10, kMaxStrips = 540;
    zeton::picture::Item item[zeton::picture::kItems]; // 抄出來的那一份
    uint32_t count = 0, seen = 0;
    uint32_t strip[kDots];
    uint64_t drawn[kMaxStrips];             // 每一條上次的樣子
    bool have = false, changed = false;
    zeton::text::Page tail{};               // 命令列：下半那一頁的最後 4 行
    zeton::text::Screen low;
  public:
    bool take();                            // 有沒有人在畫；有新的就抄進來
    void draw(volatile uint32_t* fb, const zeton::svc::ScreenInfo& s, const zeton::text::Page& pane, const zeton::text::States& font, bool all);
};
