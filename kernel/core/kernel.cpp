// Zeton kernel — class kernel：kernel.scxml 的程式全部在這裡（一張圖一個 class 一個檔案，階段一 §10.2）
//
// 進入每個 state 時，libs/scxml 直譯器呼叫同名的函式；做完由 run() 送事件：平常是 "done"，
// 動作可以用 report("error.…") 改成別的，下一步去哪裡只由狀態圖決定。
// 改 kernel.scxml 就能改開機順序，不用重新編譯。
// 每個 state 的程式放在自己的 section（.zeton.text.kernel.<state>），資料放在 .zeton.data.kernel.<state>、
// .zeton.model.kernel，tools/statemap 會產生對照表。
#include "bdm.h"
#include "kernel.h"
#include "selftest.h"
#include <zeton/arch.h>
#include <zeton/boot_info.h>
#include <zeton/cap_boot.h>
#include <zeton/charts.h>
#include <zeton/framebuffer.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/root.h>
#include <zeton/state_action.h>
#include <zeton/state_section.h>
#include <zeton/statemap_lookup.h>
#include <zeton/thread.h>
#include <zeton/trace_out.h>
#include <zeton/trap.h>


using namespace zeton;

extern "C" char __kernel_start[], __kernel_end[], __rodata_start[], kernel_stack_guard[];

// 不放進匿名 namespace：當機紀錄、GDB 看到的才是 kernel::memory()
class kernel {
    const BootInfo* boot = nullptr;
    uint64_t usable_bytes = 0;
    const char* event = "done"; // 這個 state 做完要送的事件
    bool irqs_on = false;       // traps 做完了：可以睡
    uint64_t finish_at = 0;     // 收日誌的開機：什麼時候重開機。0 = 沒有這回事
    ZETON_STATE_DATA(kernel, statemap) static inline uint32_t described = 0; // 只有 statemap 用

    void report(const char* e) { event = e; }
    // 成員函式指標的第一個字就是位址（Itanium ABI，三個架構都是）
    static uint64_t address_of(void (kernel::*fn)()) { uint64_t a[2]; __builtin_memcpy(a, &fn, sizeof a); return a[0]; }

  public:
    ZT_ENTER(kernel, console) {
        klog::puts("\n==============================\n");
        klog::puts(" Zeton kernel  (J.A.R.V.I.S)\n");
        klog::puts("==============================\n");
        klog::puts("[kern] image ");
        klog::hex(reinterpret_cast<uint64_t>(__kernel_start));
        klog::puts(" - ");
        klog::hex(reinterpret_cast<uint64_t>(__kernel_end));
        klog::puts("  phys ");
        klog::hex(g_root.kernel_phys);
        klog::puts("\n");
        // 測試（scripts/test-qemu.sh、emulator/tests）比對這一行
        const PlatformInfo& p = boot->platform;
        auto num = [](const char* label, uint64_t v) { klog::puts(label); klog::dec(v); };
        auto addr = [](const char* label, uint64_t v) { klog::puts(label); klog::hex(v); };
        num("[plat] console=", uint32_t(p.console));
        addr(" base=", p.console_base);
        num(" irq=", p.console_irq);
        num("  irqchip=", uint32_t(p.irqchip));
        addr(" base=", p.irqchip_base[0]);
        addr(",", p.irqchip_base[1]);
        num(" irqs=", p.irq_count);
        num("  clock=", p.clock_hz);
        num(" timer_irq=", p.timer_irq);
        klog::puts("\n");
    }

    ZT_ENTER(kernel, memory) {
        mm::Audit a = mm::audit();
        auto kib = [](const char* label, uint64_t v) { klog::puts(label); klog::dec(v / 1024); klog::puts("K"); };
        kib("[mm] image rx=", a.rx);
        kib(" ro=", a.ro);
        kib(" rw=", a.rw);
        kib("  direct=", a.direct);
        kib(" mmio=", a.mmio);
        klog::puts("  tables=");
        klog::dec(a.tables);
        klog::puts(a.bad ? "  W^X VIOLATED\n" : "  W^X ok\n");
        if (a.bad) report("error.wx");
    }

    // 中斷控制器、計時器；真的收到一次計時器中斷才算好。之後一直開著中斷執行
    ZT_ENTER(kernel, traps) {
        const PlatformInfo& p = boot->platform;
        trap::init(p);
        g_root.slice = p.clock_hz / 100; // 10 ms
        if (const char* err = arch::irq_init(p)) {
            klog::line("irq", err);
            return report("error.irq");
        }
        uint64_t t0 = arch::now(), t = t0;
        uint64_t before = g_root.timer_irqs;
        sched::set_alarm(t0 + p.clock_hz / 1000);
        arch::irq_enable();
        while (g_root.timer_irqs == before && (t = arch::now()) - t0 < p.clock_hz) arch::cpu_relax();
        if (g_root.timer_irqs == before) {
            arch::irq_disable();
            klog::line("irq", "no timer interrupt within 1 s");
            return report("error.timer");
        }
        irqs_on = true;
        if (p.console_irq) {
            arch::irq_unmask(p.console_irq);
            arch::early_console_rx_irq();
        }
        klog::puts("[irq] ");
        klog::puts(arch::irq_name());
        klog::puts(" ready, first timer interrupt after ");
        klog::dec((t - t0) * 1000000 / p.clock_hz);
        klog::puts(" us\n");
        klog::puts("[mm] address space ids: ");
        if (unsigned n = arch::asid_bits()) { klog::dec(n); klog::puts(" bits\n"); }
        else klog::puts("none, TLB flushed on every switch\n");
    }

    // 韌體給的記憶體地圖，實機上最常出問題的地方：完整寫進日誌檔，不印在螢幕上
    void log_memory_map() {
        static const char* const names[] = {"usable", "reserved", "acpi-reclaim", "acpi-nvs", "mmio", "loader", "kernel", "boot-files", "trace"};
        arch::irq_disable(); // 只有這一段不印出來，不能讓別人插隊
        klog::file_only(true);
        for (uint32_t i = 0; i < boot->memory_region_count; ++i) {
            const MemoryRegion& r = boot->memory[i];
            klog::puts("  ");
            klog::hex(r.base);
            klog::puts(" - ");
            klog::hex(r.base + r.pages * 4096);
            klog::puts("  ");
            klog::puts(uint32_t(r.type) < sizeof names / sizeof names[0] ? names[uint32_t(r.type)] : "?");
            klog::puts("\n");
        }
        klog::file_only(false);
        if (irqs_on) arch::irq_enable();
    }

    ZT_ENTER(kernel, framebuffer) {
        if (!klog::collecting()) fb::draw_boot_splash(); // 收日誌時畫面整個給日誌用
        klog::line("gfx", fb::available() ? "boot framebuffer ready" : "no framebuffer");

        for (uint32_t i = 0; i < boot->memory_region_count; ++i)
            if (boot->memory[i].type == MemoryType::Usable) usable_bytes += boot->memory[i].pages * 4096;
        if (boot->flags & kBootFlagMemoryMapTruncated) klog::line("mem", "WARNING: firmware memory map too long, some RAM is ignored");
        klog::puts("[mem] regions=");
        klog::dec(boot->memory_region_count);
        klog::puts("  usable=");
        klog::dec(usable_bytes / (1024 * 1024));
        klog::puts(" MiB\n[acpi] rsdp=");
        klog::hex(boot->acpi_rsdp);
        klog::puts("  dtb=");
        klog::hex(boot->dtb);
        klog::puts("\n");
        if (klog::collecting()) log_memory_map();
    }

    ZT_ENTER(kernel, ipc) {
        if (!cap::boot_init(*boot)) report("error.memory"); // 剩下的 RAM 變成權能
    }

    // 啟動使用者空間的第一支程式。它比這條執行緒優先，所以馬上就會開始跑
    ZT_ENTER(kernel, root) {
        bool missing = false;
        arch::irq_disable(); // 從這裡起動到的東西，中斷裡也會用（排程佇列、權能）
        const char* err = init::start(*boot, &missing);
        const uint64_t seen = g_root.timer_irqs;
        if (!err) sched::kick();
        arch::irq_enable();
        if (!err) { // 等 init 真的接手再往下，不然後面的日誌會印到一半被切走。中斷不來也不能卡在這裡
            for (uint64_t t0 = arch::now(); g_root.timer_irqs == seen && !g_root.init_lost && arch::now() - t0 < g_root.slice * 10;) {}
            if (!g_root.init_lost) return;
            klog::reclaim(); // 一起來就當掉：原因已經印了
            err = "z-init died right away";
        }
        klog::line("root", err);
        report(missing ? "error.root.missing" : "error.root");
    }

    ZT_ENTER(kernel, degraded) {
        klog::line("kern", "DEGRADED: z-init is not running");
    }

    ZT_ENTER(kernel, statemap) {
        if (!statemap::count()) {
            klog::line("statemap", "kernel.statemap not loaded (fault attribution disabled)");
            return;
        }
        klog::puts("[statemap] ");
        klog::dec(statemap::count());
        klog::puts(" state section(s)\n");
        described = 1;
        // 自我測試：查詢幾個已知位址
        statemap::describe(address_of(&kernel::ipc));
        statemap::describe(reinterpret_cast<uint64_t>(&described));
        statemap::describe(reinterpret_cast<uint64_t>(&usable_bytes));
        statemap::describe(reinterpret_cast<uint64_t>(&charts::kernel));
    }

    // ---- 故意犯錯的 state：平常的圖上沒有，測試把開機檔的 kernel.scxml 換成有這些 state 的版本 ----
    ZT_ENTER(kernel, test_write_text) { selftest::poke(reinterpret_cast<uint64_t>(__kernel_start)); selftest::survived(); }
    ZT_ENTER(kernel, test_write_rodata) { selftest::poke(reinterpret_cast<uint64_t>(__rodata_start)); selftest::survived(); }
    ZT_ENTER(kernel, test_write_alias) { selftest::poke(reinterpret_cast<uint64_t>(mm::p2v(mm::v2p(__kernel_start)))); selftest::survived(); }
    ZT_ENTER(kernel, test_exec_data) { reinterpret_cast<void (*)()>(selftest::code())(); selftest::survived(); }
    ZT_ENTER(kernel, test_null) {
        volatile uint64_t zero = 0; // 不讓編譯器看出是空指標
        (void)*reinterpret_cast<volatile uint32_t*>(zero);
        selftest::survived();
    }
    ZT_ENTER(kernel, test_illegal) {
#if defined(__x86_64__)
        asm volatile("ud2");
#elif defined(__aarch64__)
        asm volatile("udf #0");
#else
        asm volatile(".word 0");
#endif
        selftest::survived();
    }
    ZT_ENTER(kernel, test_helper) { klog::puts(reinterpret_cast<const char*>(uint64_t(16))); selftest::survived(); } // 錯在共用函式裡：指得出 state，指不出位址
    ZT_ENTER(kernel, test_guard) { selftest::poke(reinterpret_cast<uint64_t>(kernel_stack_guard) + 4092); selftest::survived(); }
    ZT_ENTER(kernel, test_stack) { klog::dec(selftest::eat_stack(100000)); selftest::survived(); }
    ZT_ENTER(kernel, test_caps) {
        const char* e = selftest::caps_check();
        klog::puts(e ? "[selftest] caps FAILED: " : "[selftest] caps ok\n");
        if (e) klog::line("", e);
    }

    void sleep() { // 睡到有中斷。清掉記號以後進來過中斷，就不睡
        if (!irqs_on) return arch::cpu_relax();
        arch::irq_disable();
        if (!trap::wake_pending()) {
            if (finish_at) sched::set_alarm(finish_at);
            if (charts::child() && trace::enabled()) sched::set_alarm(arch::now() + boot->platform.clock_hz / 100); // 主機命令信箱沒有中斷：每 10 ms 看一次
            arch::wait_for_interrupt();
        }
        trap::clear_wake();
        arch::irq_enable();
    }

    [[noreturn]] void run(const BootInfo& bi) {
        boot = &bi;
        const char* why = nullptr;
        scxml::Chart* k = charts::load(bi, &why); // 還不輸出日誌
        if (!k) { // 內建的也讀不懂：建置時 scxml-check 就該擋下來
            klog::line("kern", "FATAL: no usable kernel.scxml");
            klog::die();
        }
        k->start(); // → 圖上的第一個 state
        if (why) {
            klog::puts("[kern] kernel.scxml: ");
            klog::puts(why);
            klog::puts("; using the built-in one\n");
        }
        for (int i = 0; i < 64 && !k->is("idle") && !k->is("panic");) {
            bdm_look(); // 兩步之間
            if (k->is("degraded")) {
                if (k->has_pending()) k->process(); // retry → root()：又做了一步，下面照樣送結果
                if (k->is("degraded")) { event = "done"; sleep(); continue; }
            }
            const char* e = event;
            event = "done";
            k->send(e);
            ++i;
        }
        if (k->is("panic")) {
            klog::line("kern", "PANIC (kernel.scxml)");
            klog::die();
        }
        if (!k->is("idle")) {
            klog::line("kern", "FATAL: kernel.scxml did not reach idle");
            klog::die();
        }
        klog::line("kern", "init complete, idle");
        trace::release(); // 之後是 z-debugd 的
        g_root.booted = 1;
        if (g_root.init_lost) init::lost();

        // 開機完成：這條執行緒是最低優先權的 idle，之後只會睡
        if (klog::collecting()) { // 跑 20 秒（init 的自我檢查幾秒就做完），然後自己重開機（K8 做好以後由 z-init 計時）
            finish_at = arch::now() + 20 * bi.platform.clock_hz;
            klog::puts("[log] this boot collects a log: restarting in 20 s\n");
        }
        for (;;) {
            sleep();
            if (!finish_at || arch::now() < finish_at) continue;
            finish_at = 0;
            klog::finish();
        }
    }
};
ZETON_MODEL(kernel) static constinit kernel g_kernel;
ZT_OBJECT(kernel, g_kernel)

ZT_CHART("kernel.scxml") // 內建一份：開機檔沒有，或讀不懂時用

[[noreturn]] void kernel_run(const BootInfo& boot) { g_kernel.run(boot); }
