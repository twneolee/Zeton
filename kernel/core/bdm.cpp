// Zeton kernel — class bdm：bdm.scxml（Boot Debug Monitor，階段二 §6.2）的程式全部在這裡
//
// 開發版開機時處理主機命令（模擬器的 trace 裝置）。它和 kernel.scxml 在同一條執行緒上輪流跑，所以只能在兩步之間做事；
// 某一步卡死時它幫不上忙。z-init 開始跑就收掉，之後的命令由 z-debugd 讀。出貨版沒有這個檔。
#include "bdm.h"
#include <zeton/charts.h>
#include <zeton/klog.h>
#include <zeton/state_action.h>
#include <zeton/trace_out.h>

using namespace zeton;

ZT_CHART("bdm.scxml")

class bdm {
    trace::HostCommand cmd = {};

  public:
    ZT_ENTER(bdm, serving) {
        trace::Ack a = trace::Ack::BadRequest;
        if (!scxml::str_eq(cmd.module, "kernel")) a = trace::Ack::NoModule; // 服務還沒啟動
        else if (cmd.cmd == trace::Command::Event && cmd.body[0]) {
            klog::puts("[host] kernel <- ");
            klog::puts(cmd.body);
            klog::puts("\n");
            charts::kernel()->post(cmd.body); // 下一步之前處理
            a = trace::Ack::Ok;
        } else if (cmd.cmd == trace::Command::Reload) a = trace::Ack::LoadFailed; // 開機做過的事不能重來：改檔案，下次開機才用新的圖
        trace::ack(a);
        charts::child()->raise(a == trace::Ack::Ok ? "done" : "error.request");
    }
    void look() {
        if (scxml::Chart* c = charts::child(); c && c->is("waiting") && trace::poll_command(cmd)) c->send("host.command");
    }
};
static constinit bdm g_bdm;
ZT_OBJECT(bdm, g_bdm)

void bdm_look() { g_bdm.look(); }
