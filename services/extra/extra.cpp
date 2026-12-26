// z-extra — 測試執行中加入的服務：和原本就在跑的服務互相送 event、互相請求。要哪些權限寫在 manifest.xml
#include <zeton/rpc.h>
#include <zeton/service.h>

ZT_CHART("z-extra.scxml")

using namespace zeton;

class extra {
  public:
    ZT_ENTER(extra, idle) {}
    ZT_ON(extra, idle, count) {
        zt::send("z-peer", msg::number{.value = 41});
        zt::send("z-peer", msg::extra::report{.step = 7, .good = true}); // 別人都沒見過的 event：看面板和 state 印不印得出來
    }
    ZT_ON(extra, idle, number_back) { if (zt::get<msg::number_back>().value == 42 && zt::same(zt::from(), "z-peer")) zt::post("right"); }
    ZT_ON(extra, idle, look) { // 沒有磁碟也會回答：沒有東西
        static rpc::fsd::list_request q;
        static rpc::fsd::list_reply a;
        q = {};
        q.path[0] = '/';
        if (zt::call<rpc::fsd::list>("z-fsd", q, a) == zt::Called::Ok) zt::post("right");
    }
    ZT_ENTER(extra, heard) {}
    ZT_ENTER(extra, crash) { volatile uintptr_t nowhere = 0; *reinterpret_cast<volatile int*>(nowhere) = 1; }
};

int main() {
    zt::serve<rpc::extra::twice>([](int client, const rpc::extra::twice_request& q) { zt::answer<rpc::extra::twice>(client, {.value = q.value * 2}); });
    return zt::run<extra>();
}
