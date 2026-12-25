// z-gfx — class gfx：z-gfx.scxml（畫面服務，階段二 §9.1）的程式
//
// 字在共用的文字頁，z-init 寫、這裡只能讀。每 100 ms 看一次，只畫有變的字；這件事不進圖。
// 看得到畫面不等於可以畫：z-init 說 screen.yours 之後才畫，免得兩邊一起畫。
#include "../../libs/text/text.h"
#include <zeton/service.h>
#include <zeton/service_abi.h>
#include <zeton/sys.h>

ZT_CHART("z-gfx.scxml")

using namespace zeton;

class gfx {
    text::Screen screen;
    text::States states;
    uint64_t deadline = 0;                  // 0 = 沒有在等
    bool drawing = false;
    static const svc::ScreenInfo& info() { return *reinterpret_cast<const svc::ScreenInfo*>(svc::kScreenVa); }
    static const text::Page& page() { return *reinterpret_cast<const text::Page*>(svc::kTextVa); }

  public:
    ZT_ENTER(gfx, claiming) { deadline = sys::now() + zt::clock_hz(); }
    ZT_ENTER(gfx, showing) {
        deadline = 0;
        if (!info().fb_size || page().magic != text::Page::kMagic) return zt::post("error.map");
        states.open(reinterpret_cast<const void*>(svc::kStatesVa), info().states_size); // 讀不懂也沒關係：只是中文變成方框
        drawing = true;
    }
    ZT_ENTER(gfx, framebuffer) {
        screen.open(reinterpret_cast<volatile uint32_t*>(svc::kFbVa + info().fb_offset), info().width, info().height, info().stride, info().format);
        draw();
    }
    ZT_ENTER(gfx, probing) {}               // 顯示卡驅動之後才有，現在沒有人送 display.found
    ZT_ENTER(gfx, native) {}
    ZT_ENTER(gfx, headless) {
        deadline = 0;
        drawing = false;
        screen.close();
    }

    void draw() {
        const uint32_t now = page().changes;
        screen.draw(page(), states);
        zt::progress(now);                  // z-init 看這個知道我有沒有跟上
    }
    void look() {
        if (drawing) draw();
        if (!deadline || sys::now() < deadline) return;
        deadline = 0;
        zt::post("timeout");
    }
};

int main() {
    zt::poll([] { zt::self<gfx>().look(); }, 100);
    return zt::run<gfx>();
}
