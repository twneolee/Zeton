// z-gfx — class gfx：z-gfx.scxml（畫面服務，階段二 §9.1）的程式
//
// 字在共用的文字頁，z-init 寫、這裡只能讀。每 100 ms 看一次，只畫有變的字；這件事不進圖。
// 看得到畫面不等於可以畫：z-init 說 screen.yours 之後才畫，免得兩邊一起畫。
#include "../../libs/text/text.h"
#include "canvas.h"
#include <zeton/service.h>
#include <zeton/service_abi.h>

ZT_CHART("z-gfx.scxml")

using namespace zeton;

class gfx {
    text::Screen screen;
    text::States states;
    canvas picture;                         // 看流程圖的時候（z-chart）
    bool drawing = false, was = false;
    static const svc::ScreenInfo& info() { return *reinterpret_cast<const svc::ScreenInfo*>(svc::kScreenVa); }
    static const text::Page& pane() { return *reinterpret_cast<const text::Page*>(svc::kPaneVa); } // 下半：z-shell 寫的
    static const text::Page& page() { return *reinterpret_cast<const text::Page*>(svc::kTextVa); }

  public:
    ZT_ENTER(gfx, claiming) { zt::timeout(1000); }
    ZT_ENTER(gfx, showing) {
        if (!info().fb_size || page().magic != text::Page::kMagic) return zt::post("error.map");
        states.open(reinterpret_cast<const void*>(svc::kStatesVa), info().states_size); // 讀不懂也沒關係：只是中文變成方框
        drawing = true;
    }
    ZT_ENTER(gfx, framebuffer) {
        was = false;
        screen.open(reinterpret_cast<volatile uint32_t*>(svc::kFbVa + info().fb_offset), info().width, info().height, info().stride, info().format);
        draw();
    }
    ZT_ENTER(gfx, probing) {}               // 顯示卡驅動之後才有，現在沒有人送 display.found
    ZT_ENTER(gfx, native) {}
    ZT_ENTER(gfx, headless) {
        drawing = false;
        screen.close();
    }

    void draw() {
        const uint32_t now = page().changes + pane().changes;
        if (picture.take()) {
            picture.draw(reinterpret_cast<volatile uint32_t*>(svc::kFbVa + info().fb_offset), info(), pane(), states, !was);
            was = true;
            return zt::progress(now);       // 字有沒有變都看過了
        }
        if (was) {                          // 不看圖了：整個重畫
            was = false;
            screen.open(reinterpret_cast<volatile uint32_t*>(svc::kFbVa + info().fb_offset), info().width, info().height, info().stride, info().format);
        }
        screen.draw(page(), &pane(), states);
        zt::progress(now);                  // z-init 看這個知道我有沒有跟上
    }
    void look() { if (drawing) draw(); }
};

int main() {
    zt::poll([] { zt::self<gfx>().look(); }, 100);
    return zt::run<gfx>();
}
