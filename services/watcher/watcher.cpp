// z-yang、z-yin — class watcher：z-watcher.scxml（陽和陰共用，階段二 §6.1）的程式
//
// 值班的看現場頁（z-init 重啟服務前寫的，這裡只能讀）找原因，想到辦法就提案；換不換由 z-init 決定。
// 本階段用規則：同一個 state 連續當掉，而且用的是換過的圖 → 換回內建的。
#include <stddef.h>
#include <zeton/service.h>
#include <zeton/service_abi.h>

ZT_CHART("z-watcher.scxml")

using namespace zeton;

class watcher {
    uint32_t pending = 0;                   // 記下來還沒看的（位元 = 服務編號）
    uint32_t looking = 0;                   // 正在看哪一支

    static const svc::Scene& scene() { return *reinterpret_cast<const svc::Scene*>(svc::kSceneVa); }

    static uint32_t faulted() { return zt::get<msg::service_fault>().service & 15; }

  public:
    void fill(msg::fix_propose& m) { m.service = uint8_t(looking); } // 只有「哪一支」：目前的辦法只有換回內建的圖

    ZT_ENTER(watcher, standby) {}
    ZT_ENTER(watcher, monitoring) { if (pending) zt::post("fault.pending"); }
    ZT_ON(watcher, monitoring, service_fault) { pending |= 1u << faulted(); }
    ZT_ON(watcher, proposing, service_fault) { pending |= 1u << faulted(); }
    ZT_ENTER(watcher, diagnosing) {
        looking = zt::same(zt::event(), "service.fault") ? faulted() : uint32_t(__builtin_ctz(pending | 1u << 15));
        pending &= ~(1u << looking);
        const volatile auto& e = scene().e[looking];
        const uint32_t times = e.same_state;
        const bool replaced = e.chart_from == 1;
        char line[128];
        size_t n = 0;
        auto add = [&](const char* s) { for (; *s && n < sizeof line - 1; ++s) line[n++] = *s; };
        auto text = [&](const volatile char* s, size_t max) { for (size_t i = 0; i < max && s[i] && n < sizeof line - 1; ++i) line[n++] = s[i] >= ' ' && s[i] < 127 ? s[i] : '?'; };
        text(e.name, 32);
        add(" faulted in ");
        text(e.state, 32);
        const bool fix = times >= 2 && replaced;
        add(fix ? " again: propose the built-in chart" : replaced ? ": watching it" : ": it already runs the built-in chart");
        line[n] = 0;
        zt::log(line);
        zt::post(fix ? "fix.ready" : "fix.unknown");
    }
    ZT_ENTER(watcher, proposing) { zt::timeout(5000); }
    ZT_ENTER(watcher, training) { pending = 0; } // 不值班：記下來的已經不歸我看
};

int main() { return zt::run<watcher>(); }
