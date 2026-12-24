// Zeton kernel — class bdm：Boot Debug Monitor。核心裡唯一會被中斷的程式：處理主機命令和主控台按鍵，沒事就睡
//
// 現在還是一個迴圈；P3 改成 kernel.scxml 用 <invoke> 叫起的子圖時，換成 waiting()、checking()、serving()（階段二 §6.2）。
// module、klog、trap、cap 在這裡都只是工具：要送什麼 event、什麼時候送，由 bdm 決定。
#include "bdm.h"
#include <zeton/arch.h>
#include <zeton/cap.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/module.h>
#include <zeton/root.h>
#include <zeton/thread.h>
#include <zeton/trace_out.h>
#include <zeton/trap.h>

using namespace zeton;

class bdm {
    const uint64_t clock_hz = mm::boot()->platform.clock_hz;
    const bool irqs_on;
    uint64_t asked_at = 0;  // 轉給 z-debugd 的命令是什麼時候給的。0 = 沒有在等
    uint64_t finish_at = 0; // 收日誌的開機：什麼時候重開機。0 = 沒有這回事

    // 不是核心裡的模組：可能是使用者空間的服務，放進共用頁給 z-debugd 做（zeton/abi.h 的 HostMail）
    void hand_over(const trace::HostCommand& c) {
        abi::HostMail& m = klog::mail();
        uint32_t n = 0;
        auto put = [&](char ch) { if (n <= abi::HostMail::kTextMax) m.text[n] = ch; ++n; };
        for (const char* p = c.module; *p; ++p) put(*p);
        put(0);
        for (uint64_t i = 0; i < c.body_len && n <= abi::HostMail::kTextMax; ++i) put(c.body[i]);
        if (n > abi::HostMail::kTextMax) return trace::ack(trace::Ack::BadRequest); // 換狀態圖的原文放不下（P3）
        scxml::Chart* k = module::chart("kernel");
        if (!k || !k->is("idle")) return trace::ack(trace::Ack::NoModule); // z-init 不在，沒有人會做
        m.text[n] = 0;
        m.len = n;
        m.cmd = uint32_t(c.cmd);
        m.state = abi::HostMail::Asked;
        asked_at = arch::now();
    }
    bool take_answer() {
        abi::HostMail& m = klog::mail();
        const bool late = arch::now() - asked_at > 5 * clock_hz;
        if (m.state != abi::HostMail::Answered && !late) return false;
        trace::ack(late ? trace::Ack::NoModule : trace::Ack(m.ack));
        m.state = abi::HostMail::Empty;
        asked_at = 0;
        return true;
    }

    // 主機命令信箱（模擬器的 trace 裝置）：注入事件、熱重載。有處理到命令回傳 true
    bool host_command() {
        if (asked_at) return take_answer();
        trace::HostCommand c;
        if (!trace::poll_command(c)) return false;
        const int idx = module::find_index(c.module);
        if (idx < 0) {
            hand_over(c);
        } else if (c.cmd == trace::Command::Event) {
            klog::puts("[host] ");
            klog::puts(c.module);
            klog::puts(" <- ");
            klog::puts(c.body);
            klog::puts("\n");
            module::post(c.module, c.body);
            trace::ack(trace::Ack::Ok);
            module::run_pending();
        } else if (c.cmd == trace::Command::Reload) {
            klog::puts("[host] hot reload ");
            klog::puts(c.module);
            klog::puts("\n");
            const bool ok = module::reload(uint32_t(idx), c.body, c.body_len);
            trace::ack(ok ? trace::Ack::Ok : trace::Ack::LoadFailed);
            module::run_pending();
        } else {
            trace::ack(trace::Ack::BadRequest);
        }
        return true;
    }

    // 兩隻 z-init 都不見了：核心接手印日誌，告訴 kernel 的圖
    void check_init() {
        if (!g_root.init_lost) return;
        g_root.init_lost = 0;
        klog::reclaim();
        klog::line("root", "z-init is gone");
        // 主控台的中斷線還在死掉的 z-init 手上：收回來，按鍵才又會印出各模組的 state
        arch::irq_disable();
        for (uint64_t i = 0; g_root.root_cnode && i < 1ull << g_root.root_cnode->size_bits; ++i)
            if (cap::CapSlot* s = cap::slot(g_root.root_cnode, i); s->type == abi::Type::IrqHandler) {
                while (cap::revoke(s) == abi::Status::Again) {} // z-debugd 手上那一份也要，不然線還是別人的
                cap::drop(s);
            }
        arch::irq_enable();
        if (module::post("kernel", "root.lost")) module::run_pending();
    }

    void check_keys() { // 在主控台按任何鍵：看每個模組在哪個 state
        bool key = false;
        while (trap::console_char() >= 0) key = true;
        if (key) module::print_all();
    }

    void finish_log() { // 關著中斷呼叫
        if (!finish_at || arch::now() < finish_at) return;
        finish_at = 0;
        klog::finish();
    }

    void sleep() { // 關著中斷呼叫：清掉記號以後進來過中斷，就不睡
        if (trap::wake_pending()) return;
        if (finish_at) sched::set_alarm(finish_at);
        // 主機命令信箱沒有中斷：每 10 ms 看一次。沒有這個裝置就一直睡到有中斷
        if (trace::enabled()) sched::set_alarm(arch::now() + clock_hz / 100);
        arch::wait_for_interrupt();
    }

  public:
    explicit bdm(bool irqs) : irqs_on(irqs) {}

    [[noreturn]] void run() {
        if (klog::collecting()) { // 跑 20 秒（init 的自我檢查幾秒就做完），然後自己重開機
            finish_at = arch::now() + 20 * clock_hz;
            klog::puts("[log] this boot collects a log: restarting in 20 s\n");
        }
        for (;;) {
            trap::clear_wake(); // 先清再做事：做事期間進來的中斷會讓下面不睡
            while (host_command()) {}
            check_init();
            check_keys();
            if (!irqs_on) { arch::cpu_relax(); continue; }
            arch::irq_disable();
            finish_log();
            sleep();
            arch::irq_enable();
        }
    }
};

[[noreturn]] void bdm_run(bool irqs_on) { bdm(irqs_on).run(); }
