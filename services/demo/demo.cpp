// z-demo — 驗收用的測試服務：流程看 z-demo.scxml，這裡只補每個 state 要做的事
#include <zeton/scxml/api.h>
#include <zeton/service.h>

ZT_CHART("z-demo.scxml")
ZT_CHART("z-demo-steps.scxml")

static volatile int g_entered = 0, g_left = 0, g_backs = 0;

ZT_ENTER(demo, work) { g_entered = g_entered + 1; }
ZT_EXIT(demo, work) { g_left = g_left + 1; }
ZT_ON(demo, work, back) { // 進入、離開、轉移各綁一個動作：次數要對得起來，不然就是綁定沒有執行
    g_backs = g_backs + 1;
    if (g_left != g_entered || g_backs != g_entered) zt::log("BINDINGS OUT OF STEP");
}
ZT_ENTER(demo, crash) { volatile uintptr_t nowhere = 0; *reinterpret_cast<volatile int*>(nowhere) = 1; }
ZT_ENTER(demo, poke) { *reinterpret_cast<volatile int*>(zeton::scxml::kSharedBase + 0x100) = 1; }

int main() { return zt::run(); }
