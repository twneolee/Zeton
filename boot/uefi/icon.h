// Zeton 圖示：無極（外圈）生太極（陰陽圖）。loader 的開機畫面和 kernel 的日誌畫面共用
// 只用整數，邊緣用 4×4 取樣反鋸齒。座標單位：1/8 像素，(X, Y) 相對圓心，Y 向下
#pragma once
#include <stdint.h>

namespace loader::icon {

constexpr uint32_t kLight = 0xE9F2FF, kDark = 0x0A1220, kRing = 0x39B4FF, kZeton = 0x1F3D5C;

inline uint32_t mix(uint32_t a, uint32_t b, uint32_t t /*0..256*/) {
    uint32_t r = (((a >> 16) & 0xFF) * (256 - t) + ((b >> 16) & 0xFF) * t) >> 8;
    uint32_t g = (((a >> 8) & 0xFF) * (256 - t) + ((b >> 8) & 0xFF) * t) >> 8;
    uint32_t bb = ((a & 0xFF) * (256 - t) + (b & 0xFF) * t) >> 8;
    return (r << 16) | (g << 8) | bb;
}

struct Shape {
    int64_t r8, ring8, zeton_in8, zeton_out8;
};
constexpr Shape shape(uint32_t r, uint32_t stroke) { // 太極半徑 r；線寬 2 × stroke 像素；無極外圈在 1.45 r
    const int64_t wr = int64_t(r) * 8 * 29 / 20;
    return {int64_t(r) * 8, int64_t(stroke) * 16, wr - int64_t(stroke) * 6, wr + int64_t(stroke) * 6};
}
constexpr uint32_t extent(uint32_t r, uint32_t stroke) { return uint32_t(shape(r, stroke).zeton_out8 / 8) + 2; } // 圓心往外畫到幾個像素

inline uint32_t sample(const Shape& ic, int64_t X, int64_t Y, uint32_t background) {
    int64_t d2 = X * X + Y * Y;
    if (d2 <= ic.r8 * ic.r8) {
        int64_t half = ic.r8 / 2, dot = ic.r8 / 6;
        int64_t du2 = X * X + (Y + half) * (Y + half); // 上方小圓（陰），中央陽點
        int64_t dl2 = X * X + (Y - half) * (Y - half); // 下方小圓（陽），中央陰點
        if (du2 <= dot * dot) return kLight;
        if (dl2 <= dot * dot) return kDark;
        if (du2 <= half * half) return kDark;
        if (dl2 <= half * half) return kLight;
        return X > 0 ? kLight : kDark;
    }
    int64_t ro = ic.r8 + ic.ring8;
    if (d2 <= ro * ro) return kRing;
    if (d2 >= ic.zeton_in8 * ic.zeton_in8 && d2 <= ic.zeton_out8 * ic.zeton_out8) return kZeton;
    return background;
}

// background(y) → 那一列的底色；put(x, y, rgb)：超出畫面的自己擋
template <class Background, class Put>
void draw(int32_t cx, int32_t cy, uint32_t r, uint32_t stroke, Background&& bg, Put&& put) {
    const Shape ic = shape(r, stroke);
    const int64_t glow_in = ic.r8 + ic.ring8, glow_out = ic.r8 * 5 / 4;
    const int32_t ext = int32_t(extent(r, stroke));
    for (int32_t py = -ext; py <= ext; ++py) {
        const uint32_t background = bg(cy + py);
        for (int32_t px = -ext; px <= ext; ++px) {
            const int64_t X0 = int64_t(px) * 8, Y0 = int64_t(py) * 8;
            // 四個角一樣 → 整格同色；否則 4×4 取樣平均
            const uint32_t c00 = sample(ic, X0 - 3, Y0 - 3, background), c11 = sample(ic, X0 + 3, Y0 + 3, background);
            const uint32_t c01 = sample(ic, X0 - 3, Y0 + 3, background), c10 = sample(ic, X0 + 3, Y0 - 3, background);
            uint32_t out = c00;
            if (c00 != c11 || c00 != c01 || c00 != c10) {
                uint32_t r_ = 0, g_ = 0, b_ = 0;
                for (int sy = 0; sy < 4; ++sy)
                    for (int sx = 0; sx < 4; ++sx) {
                        const uint32_t c = sample(ic, X0 - 3 + sx * 2, Y0 - 3 + sy * 2, background);
                        r_ += c >> 16;
                        g_ += (c >> 8) & 0xFF;
                        b_ += c & 0xFF;
                    }
                out = ((r_ / 16) << 16) | ((g_ / 16) << 8) | (b_ / 16);
            }
            if (out == background) { // 太極外的光暈（只在背景上）
                const int64_t d2 = X0 * X0 + Y0 * Y0;
                if (d2 > glow_in * glow_in && d2 < glow_out * glow_out)
                    out = mix(background, kRing, uint32_t((glow_out * glow_out - d2) * 64 / (glow_out * glow_out - glow_in * glow_in)));
            }
            put(cx + px, cy + py, out);
        }
    }
}

} // namespace loader::icon
