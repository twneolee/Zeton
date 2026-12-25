// z-peer — 和 z-demo 直接互送事件的測試服務，也負責故意搞破壞
// 它的 number、number.back 比 z-demo 的多一個欄位（newer.xml）：新的收舊的，沒有的是 0；舊的收新的，多的略過
#include <zeton/service.h>
#include <zeton/service_abi.h>

ZT_CHART("z-peer.scxml")

using namespace zeton;
static svc::EventRing& out() { return *reinterpret_cast<svc::EventRing*>(svc::kPeerVa + 0x1000); } // 送給 z-demo 的那條（它是唯一的往來對象）

class peer {
  public:
    ZT_ON(peer, here, number) { 
        const auto m = zt::get<msg::number>();
        const uint64_t v = m.value + 1 + m.twice;    // z-demo 沒有給 twice，一定是 0
        zt::send(zt::from(), msg::number_back{.value = v, .twice = v * 2});
    }
    ZT_ON(peer, here, scribble) { out().head = out().head + 1000; }                                  // 不照規矩寫，z-demo 要受得了
    ZT_ON(peer, here, spoof) { svc::push(out(), svc::RingOp::Event, {}, "peer.down.z-peer"); zt::send("z-demo", msg::nothing{}); } // 假冒 z-init
    ZT_ON(peer, here, forge) { // 假冒「做完了」「出錯了」：規矩地送會被擋下來；直接寫進通道的，對方也不收
        static const char* const names[] = {"done", "error", "error.x", "peer", "done.y"};
        for (const char* n : names) {
            if (zt::send("z-demo", n, {})) return; // 居然送得出去：不送後面的，z-demo 就等不到
            svc::push(out(), svc::RingOp::Event, {}, n);
        }
        zt::send("z-demo", msg::done2{}); // 只是開頭像，照常收到
        zt::send("z-demo", msg::errors{});
    }
    ZT_ENTER(peer, crash) { volatile uintptr_t nowhere = 0; *reinterpret_cast<volatile int*>(nowhere) = 1; }
};

int main() { return zt::run<peer>(); }
