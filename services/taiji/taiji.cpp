// z-taiji — class taiji：z-taiji.scxml（太極，階段二 §6.1）的程式：決定陽和陰誰值班、誰訓練
//
// 故障由 z-init 送來，圖上的 <send> 轉給值班的，內容照抄（fill）。
#include <zeton/service.h>

ZT_CHART("z-taiji.scxml")

class taiji {
    bool yin = false;                       // 現在用哪一支：都在的時候就用它

    void on_duty(bool is_yin) {
        yin = is_yin;
        zt::timeout(10000);                 // 角色每 10 秒重說一次：event 漏掉一次，最多 10 秒就補回來
    }

  public:
    void fill(msg::service::fault& m) { m = zt::get<msg::service::fault>(); }

    ZT_ENTER(taiji, choosing) {
        if (zt::same(zt::event(), "swap")) yin = !yin;
        if (!zt::up(yin ? "z-yin" : "z-yang")) yin = !yin;
        zt::post(!zt::up(yin ? "z-yin" : "z-yang") ? "pick.none" : yin ? "pick.yin" : "pick.yang");
    }
    ZT_ENTER(taiji, yang_monitors) { on_duty(false); }
    ZT_ENTER(taiji, yin_monitors) { on_duty(true); }
    ZT_ENTER(taiji, waiting) { zt::log("nobody is on watch"); }
};

int main() { return zt::run<taiji>(); }
