// Zeton — 開機期 framebuffer（正式顯示驅動之後由 services/gfx 微服務接手）
#pragma once
#include <zeton/boot_info.h>

namespace zeton::fb {

void init(const Framebuffer& fb);
bool available();
void clear(uint32_t rgb);
void fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb);
void draw_boot_splash();

} // namespace zeton::fb
