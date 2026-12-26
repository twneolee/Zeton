// z-yang、z-yin — class agent：z-agent.scxml（陽和陰共用，階段二 §6.1）的程式
//
// 值班的看現場頁（z-init 重啟服務前寫的，這裡只能讀）找原因，想到辦法就提案；換不換由 z-init 決定。
// 本階段用規則：同一個 state 連續當掉，而且用的是換過的圖 → 換回內建的。
#include <stddef.h>
#include <zeton/service.h>
#include <zeton/service_abi.h>

ZT_CHART("z-agent.scxml")

using namespace zeton;

class agent {
    uint64_t pending = 0;                   // 記下來還沒看的（位元 = 現場頁的第幾格）
    uint32_t looking = 0;                   // 正在看哪一支（第幾格）

    static const svc::Scene& scene() { return *reinterpret_cast<const svc::Scene*>(svc::kSceneVa); }

    static int faulted() { return svc::index_of_number(zt::get<msg::service::fault>().service, svc::kMaxServices); } // -1 = 沒說
    void remember() {
        if (const int i = faulted(); i >= 0) pending |= 1ull << i;
        else zt::log("a service.fault does not name a service, ignored");
    }

  public:
    void fill(msg::agent::propose& m) { m.service = svc::number_of_index(looking); } // 只有「哪一支」：目前的辦法只有換回內建的圖

    ZT_ENTER(agent, standby) {}
    ZT_ENTER(agent, monitoring) { if (pending) zt::post("fault.pending"); }
    ZT_ON(agent, monitoring, service_fault) { remember(); }
    ZT_ON(agent, proposing, service_fault) { remember(); }
    ZT_ENTER(agent, diagnosing) {
        if (!pending) return zt::post("agent.unknown"); // 送來的那個沒說是哪一支
        const int now = faulted(); // 剛送來的先看，再看之前記下來的
        looking = now >= 0 ? uint32_t(now) : uint32_t(__builtin_ctzll(pending));
        pending &= ~(1ull << looking);
        const volatile auto& e = scene().e[looking];
        const uint32_t times = e.same_state;
        const bool replaced = e.chart_from == 1;
        char line[128];
        size_t n = 0;
        auto add = [&](const char* s) { for (; *s && n < sizeof line - 1; ++s) line[n++] = *s; };
        auto text = [&](const volatile char* s, size_t max) { for (size_t i = 0; i < max && s[i] && n < sizeof line - 1; ++i) line[n++] = s[i] >= ' ' && s[i] < 127 ? s[i] : '?'; };
        text(e.name, 32);
        const bool started = e.state[0];
        add(started ? " faulted in " : " faulted before its first state");
        text(e.state, 32);
        const bool fix = times >= 2 && replaced;
        add(fix ? " again: propose the built-in chart" : replaced ? ": watching it" : ": it already runs the built-in chart");
        line[n] = 0;
        zt::log(line);
        zt::post(fix ? "agent.ready" : "agent.unknown");
    }
    ZT_ENTER(agent, proposing) { zt::timeout(5000); }
    ZT_ENTER(agent, training) { pending = 0; } // 不值班：記下來的已經不歸我看
};

int main() { return zt::run<agent>(); }
