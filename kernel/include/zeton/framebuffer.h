// Zeton — 開機期 framebuffer（正式顯示驅動之後由 services/gfx 微服務接手）
#pragma once
#include <zeton/boot_info.h>

namespace zeton::fb {

void init(const Framebuffer& fb);
bool available();
void clear(uint32_t rgb);
void fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb);
void draw_boot_splash();

// 文字畫面（日誌用）：清掉整個畫面，上方中間放圖示，字從圖示下面開始；寫滿往上捲半頁
bool text_start();
void text_putc(char c);
bool text_size(uint32_t& cols, uint32_t& rows); // 文字畫面有幾欄幾列；還不能用時回 false
void text_at(uint32_t col, uint32_t row, char c);   // 直接放在某一格，不捲動

} // namespace zeton::fb
