// z-peer — 和 z-demo 直接互送事件的測試服務，也負責故意搞破壞
#include <zeton/service.h>
#include <zeton/service_abi.h>

ZT_CHART("z-peer.scxml")

using namespace zeton;
static svc::EventRing& out() { return *reinterpret_cast<svc::EventRing*>(svc::kPeerVa + 0x1000); } // 送給 z-demo 的那條（它是唯一的往來對象）

ZT_ON(peer, here, number) { zt::send(zt::from(), "number.back", zt::data() + 1); }
ZT_ON(peer, here, scribble) { out().head = out().head + 1000; }                                  // 不照規矩寫，z-demo 要受得了
ZT_ON(peer, here, spoof) { svc::push(out(), svc::RingOp::Event, 0, "peer.down.z-peer"); zt::send("z-demo", "nothing"); } // 假冒 z-init
ZT_ENTER(peer, crash) { volatile uintptr_t nowhere = 0; *reinterpret_cast<volatile int*>(nowhere) = 1; }

int main() { return zt::run(); }
