// z-demo — 驗收用的測試服務：流程看 z-demo.scxml，這裡只補每個 state 要做的事
#include <zeton/rpc.h>
#include <zeton/scxml/api.h>
#include <zeton/service.h>

ZT_CHART("z-demo.scxml")
ZT_CHART("z-demo-steps.scxml")

static bool same(const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }

class demo {
    volatile int entered = 0, left = 0, backs = 0;

  public:
    ZT_ENTER(demo, work) { entered = entered + 1; }
    ZT_EXIT(demo, work) { left = left + 1; }
    ZT_ON(demo, work, back) { // 進入、離開、轉移各綁一個動作：次數要對得起來，不然就是綁定沒有執行
        backs = backs + 1;
        if (left != entered || backs != entered) zt::log("BINDINGS OUT OF STEP");
    }
    ZT_ENTER(demo, crash) { volatile uintptr_t nowhere = 0; *reinterpret_cast<volatile int*>(nowhere) = 1; }
    ZT_ENTER(demo, poke) { *reinterpret_cast<volatile int*>(zeton::scxml::kSharedBase + 0x100) = 1; }

    // 直接送給別的服務：從程式送、帶著內容，看得到是誰送的
    ZT_ON(demo, idle, count) { zt::send("z-peer", msg::number{.value = 41}); }
    ZT_ON(demo, idle, number_back) { if (zt::get<msg::number_back>().value == 42 && same(zt::from(), "z-peer")) zt::post("right"); }
    ZT_ON(demo, idle, ask) { // 執行中才加入的服務（services/extra）：沒加入時叫不到
        rpc::extra::twice_reply a{};
        if (zt::call<rpc::extra::twice>("z-extra", {.value = 21}, a) == zt::Called::Ok && a.value == 42) zt::post("right");
    }
    ZT_ON(demo, idle, stranger) { // 清單上沒有的、只有框架能送的名稱：都送不出去
        if (!zt::send("z-echo", msg::hello{}) && !zt::send("z-nobody", msg::hello{}) && !zt::send("z-peer", "peer.down.z-demo", {})) zt::post("right");
    }
    ZT_ON(demo, idle, flood) { // 滿了就回 false，不會卡在這裡
        for (int i = 0; i < 1000000; ++i)
            if (!zt::send("z-peer", msg::noise{})) { zt::post("right"); return; }
    }

    ZT_ON(demo, idle, guest) { // 一般人（services.xml 的 <manage user="guest"/>）：看得到狀況，管理者的命令全部被拒絕
        using zeton::svc::ManageOp, zeton::svc::ManageResult;
        static const struct { ManageOp op; const char* arg; } no[] = {{ManageOp::Restart, "z-peer"}, {ManageOp::Kill, "z-peer"}, {ManageOp::Send, "z-peer crash"}, {ManageOp::Gdb, "z-peer"}, {ManageOp::Log, ""}};
        bool ok = true;
        for (const auto& n : no) ok = ok && zt::manage(n.op, n.arg).result == ManageResult::Denied && zt::manage(n.op, n.arg, 0, true).result == ManageResult::Denied;
        ok = ok && zt::manage(ManageOp::State, "z-peer").result == ManageResult::Ok && zt::manage(ManageOp::State, "z-nobody").result == ManageResult::Absent;
        for (uint32_t job = 1; job < 20; ++job) ok = ok && zt::manage(ManageOp::Job, "", job).result == ManageResult::NoJob && zt::manage(ManageOp::Cancel, "", job).result == ManageResult::NoJob; // 別人的工作：當作沒有
        const auto r = zt::manage(ManageOp::Ps, "");
        if (ok && r.result == ManageResult::Ok && r.size > 100) zt::post("right");
    }

    ZT_ENTER(demo, ordering) { zt::post("done"); } // 動作的結果要比已經在排隊的 go 先處理
};

bool disk_test(const char* ev, const zeton::svc::Body&); // disktest.cpp
int main() {
    zt::on_message(disk_test);
    return zt::run<demo>();
}
