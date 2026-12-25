// Zeton kernel — class netd：z-netd.scxml 的程式。這個模組還沒有動作，只有測試用的 state（圖換成多了 test_* 的版本才會進去）
//
// 模組的動作犯錯：只丟掉那次動作、重新載入那個模組（test_irqoff 例外，要停機）
#include "selftest.h"
#include <zeton/arch.h>
#include <zeton/klog.h>
#include <zeton/module.h>
#include <zeton/state_action.h>

using namespace zeton;

class netd {
  public:
    ZT_ENTER(netd, test_null) {
        volatile uint64_t zero = 0;
        (void)*reinterpret_cast<volatile uint32_t*>(zero);
        selftest::survived();
    }
    ZT_ENTER(netd, test_stack) { klog::dec(selftest::eat_stack(100000)); selftest::survived(); }
    ZT_ENTER(netd, test_illegal) {
#if defined(__x86_64__)
        asm volatile("ud2");
#elif defined(__aarch64__)
        asm volatile("udf #0");
#else
        asm volatile(".word 0");
#endif
        selftest::survived();
    }
    ZT_ENTER(netd, test_helper) { klog::puts(reinterpret_cast<const char*>(uint64_t(16))); selftest::survived(); } // 錯在共用函式裡
    ZT_ENTER(netd, test_irqoff) { arch::irq_disable(); test_null(); } // 關著中斷：當成改到一半的共用資料
};
static constinit netd g_netd;
ZT_OBJECT(netd, g_netd)
