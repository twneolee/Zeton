// Zeton — 開機期 framebuffer（正式顯示驅動之後由 services/gfx 微服務接手）
#pragma once
#include <zeton/boot_info.h>

namespace zeton::fb {

void init(const Framebuffer& fb);
bool available();
void clear(uint32_t rgb);
void fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb);
void draw_boot_splash();

// 文字畫面（日誌用）：清掉整個畫面，從左上角開始；寫滿往上捲半頁
bool text_start();
void text_putc(char c);

} // namespace zeton::fb
