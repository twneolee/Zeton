// Zeton kernel — C++ 進入點
//
// kernel 自己的開機流程由狀態圖 kernel/kernel.scxml 驅動：
//   console → framebuffer → ipc → modules → statemap → idle
// 進入每個 state 時，libs/scxml 直譯器呼叫 ZETON_STATE_ACTION 綁定的函式；kmain 只負責送 "done"。
// 改 kernel.scxml 就能改開機順序，不用重新編譯。
// 每個 state 的程式放在自己的 section（.zeton.text.kernel.<state>），
// 資料放在 .zeton.data.kernel.<state> / .zeton.model.kernel，tools/statemap 會產生對照表。
#include <zeton/arch.h>
#include <zeton/boot_info.h>
#include <zeton/framebuffer.h>
#include <zeton/ipc.h>
#include <zeton/klog.h>
#include <zeton/module.h>
#include <zeton/state_section.h>
#include <zeton/statemap_lookup.h>
#include <zeton/trace_out.h>

using namespace zeton;

extern "C" void (*__init_array_start[])();
extern "C" void (*__init_array_end[])();
extern "C" char __kernel_start[], __kernel_end[];

namespace {

// ---- datamodel：跨 state 保存 ----
ZETON_MODEL(kernel) BootInfo* g_boot = nullptr;
ZETON_MODEL(kernel) uint64_t g_usable_bytes = 0;

// ---- state 私有資料 ----
ZETON_STATE_DATA(kernel, modules) uint32_t g_registered = 0;

void run_global_constructors() {
    for (auto* f = __init_array_start; f != __init_array_end; ++f) (*f)();
}

// ---- states ----
ZETON_STATE_TEXT(kernel, console) void st_console() {
    arch::early_console_init(&g_boot->platform);
    klog::puts("\n==============================\n");
    klog::puts(" Zeton kernel  (J.A.R.V.I.S)\n");
    klog::puts("==============================\n");
    klog::puts("[kern] image ");
    klog::hex(reinterpret_cast<uint64_t>(__kernel_start));
    klog::puts(" - ");
    klog::hex(reinterpret_cast<uint64_t>(__kernel_end));
    klog::puts("  phys ");
    klog::hex(g_boot->kernel_phys);
    klog::puts("\n");
    // 測試（os/scripts/test-qemu.sh、emulator/tests）比對這一行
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

ZETON_STATE_TEXT(kernel, framebuffer) void st_framebuffer() {
    fb::init(g_boot->framebuffer);
    fb::draw_boot_splash();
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
}

ZETON_STATE_TEXT(kernel, ipc) void st_ipc() {
    ipc::init();
    klog::line("ipc", "endpoint table ready");
}

ZETON_STATE_TEXT(kernel, modules) void st_modules() {
    module::start_all();  // 啟動其他模組的狀態圖（kernel 自己的已在執行）
    g_registered = module::count();
    klog::puts("[module] ");
    klog::dec(g_registered);
    klog::puts(" SCXML module(s) registered");
    klog::puts(trace::enabled() ? " (trace on)\n" : "\n");
}

ZETON_STATE_TEXT(kernel, statemap) void st_statemap() {
    if (!statemap::init(*g_boot)) {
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
ZETON_STATE_ACTION(kernel, framebuffer, st_framebuffer)
ZETON_STATE_ACTION(kernel, ipc, st_ipc)
ZETON_STATE_ACTION(kernel, modules, st_modules)
ZETON_STATE_ACTION(kernel, statemap, st_statemap)

} // namespace

extern "C" [[noreturn]] void kmain(BootInfo* bi) {
    if (!bi || bi->magic != kBootInfoMagic || bi->version != kBootInfoVersion) {
        arch::early_console_init(nullptr);
        klog::line("boot", "invalid BootInfo, halting");
        arch::halt_forever();
    }
    run_global_constructors();
    g_boot = bi;

    trace::init(*bi);
    module::load_all(*bi); // 解析所有 *.scxml（含 kernel.scxml），還不輸出日誌

    if (scxml::Chart* k = module::chart("kernel")) {
        k->start(); // → console（動作：初始化主控台）
        for (int i = 0; i < 32 && !k->is("idle"); ++i) {
            k->send("done");
            module::run_pending();
        }
        if (!k->is("idle")) klog::line("kern", "kernel.scxml did not reach idle");
    } else {
        // 沒有 kernel.scxml：照預設順序
        st_console();
        klog::line("kern", "kernel.scxml missing, using built-in boot order");
        st_framebuffer();
        st_ipc();
        st_modules();
        st_statemap();
    }

    // 下一階段：頁框配置器 → 分頁 → GDT/IDT/中斷（例外時用 statemap::describe 回報 state）→ 排程器
    klog::line("kern", "init complete, idle");
    // idle：輪詢主機命令信箱（注入事件、熱重載）。有中斷之後改成 wfi / hlt 等待
    for (;;) {
        module::poll();
        arch::cpu_relax();
    }
}
