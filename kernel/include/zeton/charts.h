// Zeton — 核心自己的狀態圖：kernel.scxml，和開發版開機時用 <invoke> 叫起的 bdm.scxml。其他的圖都在使用者空間的服務裡
//
// 這裡只是工具：載入圖、進入 state 時呼叫那張圖的 class 裡同名的函式（zeton/state_action.h）。要送什麼 event 由叫它的人決定。
#pragma once
#include <zeton/boot_info.h>
#include <zeton/scxml/chart.h>

namespace zeton::charts {

// 載入 kernel.scxml：先用開機檔的，沒有或讀不懂就用映像裡的（*why = 為什麼）。流程只寫在圖上，所以不能沒有圖；nullptr = 內建的也讀不懂
scxml::Chart* load(const BootInfo& bi, const char** why);
scxml::Chart* kernel();              // 還沒載入是 nullptr
scxml::Chart* child();               // bdm.scxml；沒叫起、收掉了、出貨版都是 nullptr
void print_active(const char* head); // kernel 的圖現在在哪個 state

} // namespace zeton::charts
