// Zeton kernel — C++ 進入點
//
// kernel 自己的開機流程由狀態圖 kernel/kernel.scxml 驅動：
//   console → memory → traps → framebuffer → ipc → modules → statemap → root → idle
// 進入每個 state 時，libs/scxml 直譯器呼叫 ZETON_STATE_ACTION 綁定的函式；做完由 kmain 送事件：
// 平常是 "done"，動作可以用 report("error.…") 改成別的，失敗要去哪裡由狀態圖決定。
// 狀態圖原文在 BootInfo 的模組記憶體裡，要有正式頁表才讀得到，所以 mm::init 在狀態圖之前做。
// 改 kernel.scxml 就能改開機順序，不用重新編譯。
// 每個 state 的程式放在自己的 section（.zeton.text.kernel.<state>），
// 資料放在 .zeton.data.kernel.<state> / .zeton.model.kernel，tools/statemap 會產生對照表。
#include <zeton/arch.h>
#include <zeton/boot_info.h>
#include <zeton/cap_boot.h>
#include <zeton/framebuffer.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/module.h>
#include <zeton/root.h>
#include <zeton/state_section.h>
#include <zeton/statemap_lookup.h>
#include <zeton/thread.h>
#include <zeton/trace_out.h>
#include <zeton/trap.h>

using namespace zeton;

extern "C" void (*__init_array_start[])();
extern "C" void (*__init_array_end[])();
extern "C" char __kernel_start[], __kernel_end[];

namespace {

// ---- datamodel：跨 state 保存 ----
ZETON_MODEL(kernel) const BootInfo* g_boot = nullptr;
ZETON_MODEL(kernel) uint64_t g_usable_bytes = 0;
ZETON_MODEL(kernel) const char* g_event = "done"; // 這個 state 做完要送的事件
ZETON_MODEL(kernel) bool g_irqs_on = false;       // traps 做完了：主迴圈可以睡

// ---- state 私有資料 ----
ZETON_STATE_DATA(kernel, modules) uint32_t g_registered = 0;

void report(const char* event) { g_event = event; }

void run_global_constructors() {
    for (auto* f = __init_array_start; f != __init_array_end; ++f) (*f)();
}

// ---- states ----
ZETON_STATE_TEXT(kernel, console) void st_console() {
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
    const PlatformInfo& p = g_boot->platform;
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

ZETON_STATE_TEXT(kernel, memory) void st_memory() {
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

// 中斷控制器、計時器；真的收到一次計時器中斷才算好。之後 kmod 一直開著中斷執行
ZETON_STATE_TEXT(kernel, traps) void st_traps() {
    const PlatformInfo& p = g_boot->platform;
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
    g_irqs_on = true;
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
    for (uint32_t i = 0; i < g_boot->memory_region_count; ++i) {
        const MemoryRegion& r = g_boot->memory[i];
        klog::puts("  ");
        klog::hex(r.base);
        klog::puts(" - ");
        klog::hex(r.base + r.pages * 4096);
        klog::puts("  ");
        klog::puts(uint32_t(r.type) < sizeof names / sizeof names[0] ? names[uint32_t(r.type)] : "?");
        klog::puts("\n");
    }
    klog::file_only(false);
    if (g_irqs_on) arch::irq_enable();
}

ZETON_STATE_TEXT(kernel, framebuffer) void st_framebuffer() {
    if (!klog::collecting()) fb::draw_boot_splash(); // 收日誌時畫面整個給日誌用
    klog::line("gfx", fb::available() ? "boot framebuffer ready" : "no framebuffer");

    for (uint32_t i = 0; i < g_boot->memory_region_count; ++i)
        if (g_boot->memory[i].type == MemoryType::Usable) g_usable_bytes += g_boot->memory[i].pages * 4096;
    if (g_boot->flags & kBootFlagMemoryMapTruncated) klog::line("mem", "WARNING: firmware memory map too long, some RAM is ignored");
    klog::puts("[mem] regions=");
    klog::dec(g_boot->memory_region_count);
    klog::puts("  usable=");
    klog::dec(g_usable_bytes / (1024 * 1024));
    klog::puts(" MiB\n[acpi] rsdp=");
    klog::hex(g_boot->acpi_rsdp);
    klog::puts("  dtb=");
    klog::hex(g_boot->dtb);
    klog::puts("\n");
    if (klog::collecting()) log_memory_map();
}

ZETON_STATE_TEXT(kernel, ipc) void st_ipc() {
    if (!cap::boot_init(*g_boot)) report("error.memory"); // 剩下的 RAM 變成權能
}

ZETON_STATE_TEXT(kernel, modules) void st_modules() {
    module::start_all();  // 啟動其他模組的狀態圖（kernel 自己的已在執行）
    g_registered = module::count();
    klog::puts("[module] ");
    klog::dec(g_registered);
    klog::puts(" SCXML module(s) registered");
    klog::puts(trace::enabled() ? " (trace on)\n" : "\n");
}

// 啟動使用者空間的第一支程式。它比 kmod 優先，所以馬上就會開始跑
ZETON_STATE_TEXT(kernel, root) void st_root() {
    bool missing = false;
    arch::irq_disable(); // 從這裡起動到的東西，中斷裡也會用（排程佇列、權能）
    const char* err = init::start(*g_boot, &missing);
    const uint64_t seen = g_root.timer_irqs;
    if (!err) sched::kick();
    arch::irq_enable();
    if (!err) { // 等 init 真的接手再往下，不然後面的日誌會印到一半被切走。中斷不來也不能卡在這裡
        for (uint64_t t0 = arch::now(); g_root.timer_irqs == seen && arch::now() - t0 < g_root.slice * 10;) {}
        return;
    }
    klog::line("root", err);
    report(missing ? "error.root.missing" : "error.root");
}

ZETON_STATE_TEXT(kernel, degraded) void st_degraded() {
    klog::line("kern", "DEGRADED: z-init is not running, modules and host commands still work");
}

ZETON_STATE_TEXT(kernel, statemap) void st_statemap() {
    if (!statemap::count()) {
        klog::line("statemap", "kernel.statemap not loaded (fault attribution disabled)");
        return;
    }
    klog::puts("[statemap] ");
    klog::dec(statemap::count());
    klog::puts(" state section(s)\n");
    // 自我測試：查詢幾個已知位址
    statemap::describe(reinterpret_cast<uint64_t>(&st_ipc));
    statemap::describe(reinterpret_cast<uint64_t>(&g_registered));
    statemap::describe(reinterpret_cast<uint64_t>(&g_usable_bytes));
    statemap::describe(reinterpret_cast<uint64_t>(&run_global_constructors));
}

// 狀態 → 動作綁定（kernel.scxml 的 state id）
ZETON_STATE_ACTION(kernel, console, st_console)
ZETON_STATE_ACTION(kernel, memory, st_memory)
ZETON_STATE_ACTION(kernel, traps, st_traps)
ZETON_STATE_ACTION(kernel, framebuffer, st_framebuffer)
ZETON_STATE_ACTION(kernel, ipc, st_ipc)
ZETON_STATE_ACTION(kernel, modules, st_modules)
ZETON_STATE_ACTION(kernel, statemap, st_statemap)
ZETON_STATE_ACTION(kernel, root, st_root)
ZETON_STATE_ACTION(kernel, degraded, st_degraded)

// kmod：核心裡唯一會被中斷的程式。處理主機命令和主控台按鍵，沒事就睡
[[noreturn]] void kmod_loop() {
    // 收日誌的開機：跑 20 秒（init 的自我檢查幾秒就做完），然後自己重開機
    uint64_t finish_at = klog::collecting() ? arch::now() + 20 * g_boot->platform.clock_hz : 0;
    if (finish_at) klog::puts("[log] this boot collects a log: restarting in 20 s\n");
    for (;;) {
        trap::clear_wake(); // 先清再做事：做事期間進來的中斷會讓下面不睡
        while (module::poll()) {}
        if (g_root.init_lost) {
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
        bool key = false;
        while (trap::console_char() >= 0) key = true;
        if (key) module::print_all(); // 在主控台按任何鍵：看每個模組在哪個 state
        if (!g_irqs_on) { arch::cpu_relax(); continue; }
        arch::irq_disable();
        if (finish_at && arch::now() >= finish_at) { finish_at = 0; klog::finish(); }
        if (!trap::wake_pending()) {
            if (finish_at) sched::set_alarm(finish_at);
            // 主機命令信箱（模擬器的 trace 裝置）沒有中斷：每 10 ms 看一次。沒有這個裝置就一直睡到有中斷
            if (trace::enabled()) sched::set_alarm(arch::now() + g_boot->platform.clock_hz / 100);
            arch::wait_for_interrupt();
        }
        arch::irq_enable();
    }
}

} // namespace

// entry.S 呼叫：已經在高位址，用的還是暫時頁表。兩個參數都是實體位址（暫時頁表有恆等對映）
extern "C" [[noreturn]] void kmain(const BootInfo* bi, uint64_t kernel_phys) {
    arch::cpu_init();
    if (!bi || bi->magic != kBootInfoMagic || bi->version != kBootInfoVersion) {
        arch::early_console_init(nullptr);
        klog::line("boot", "invalid BootInfo, halting");
        arch::halt_forever();
    }
    run_global_constructors();
    if (uint64_t box = find_logbox(*bi)) klog::attach(reinterpret_cast<LogBox*>(box), bi->platform.clock_hz); // 暫時頁表有對映它
    arch::early_console_init(&bi->platform);
    if (const char* err = mm::init(bi, kernel_phys)) {
        klog::puts("\n[mm] FATAL: ");
        klog::puts(err);
        klog::puts("\n");
        klog::die();
    }
    arch::drop_low_mappings(mm::kImageBase - kernel_phys);
    sched::init();
    g_boot = mm::boot();
    Framebuffer f = g_boot->framebuffer; // 越早越好：之後停機時螢幕上看得到原因
    if (f.base) f.base = reinterpret_cast<uint64_t>(mm::map_mmio(f.base, f.size, MemKind::WriteCombine));
    fb::init(f);
    if (klog::collecting()) klog::to_screen();

    statemap::init(*g_boot); // 越早越好：之後任何一步故障都指得出 state
    trace::init(*g_boot);
    module::load_all(*g_boot); // 解析所有 *.scxml（含 kernel.scxml），還不輸出日誌

    if (scxml::Chart* k = module::chart("kernel")) {
        k->start(); // → console（動作：初始化主控台）
        for (int i = 0; i < 32 && !k->is("idle") && !k->is("degraded"); ++i) {
            const char* ev = g_event;
            g_event = "done";
            k->send(ev);
            module::run_pending();
        }
        if (k->is("panic")) {
            klog::line("kern", "PANIC (kernel.scxml)");
            klog::die();
        }
        if (!k->is("idle") && !k->is("degraded")) klog::line("kern", "kernel.scxml did not reach idle");
    } else {
        // 沒有 kernel.scxml：照預設順序
        st_console();
        klog::line("kern", "kernel.scxml missing, using built-in boot order");
        st_memory();
        st_traps();
        st_framebuffer();
        st_ipc();
        st_modules();
        st_statemap();
        st_root();
    }

    klog::line("kern", "init complete, idle");
    kmod_loop();
}
