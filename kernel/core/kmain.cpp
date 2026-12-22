// Zeton kernel — C++ 進入點
//
// kernel 自己的開機流程由狀態圖 kernel/kernel.scxml 驅動：
//   console → memory → framebuffer → ipc → modules → statemap → idle
// 進入每個 state 時，libs/scxml 直譯器呼叫 ZETON_STATE_ACTION 綁定的函式；做完由 kmain 送事件：
// 平常是 "done"，動作可以用 report("error.…") 改成別的，失敗要去哪裡由狀態圖決定。
// 狀態圖原文在 BootInfo 的模組記憶體裡，要有正式頁表才讀得到，所以 mm::init 在狀態圖之前做。
// 改 kernel.scxml 就能改開機順序，不用重新編譯。
// 每個 state 的程式放在自己的 section（.zeton.text.kernel.<state>），
// 資料放在 .zeton.data.kernel.<state> / .zeton.model.kernel，tools/statemap 會產生對照表。
#include <zeton/arch.h>
#include <zeton/boot_info.h>
#include <zeton/framebuffer.h>
#include <zeton/ipc.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/module.h>
#include <zeton/root.h>
#include <zeton/state_section.h>
#include <zeton/statemap_lookup.h>
#include <zeton/trace_out.h>

using namespace zeton;

extern "C" void (*__init_array_start[])();
extern "C" void (*__init_array_end[])();
extern "C" char __kernel_start[], __kernel_end[];

namespace {

// ---- datamodel：跨 state 保存 ----
ZETON_MODEL(kernel) const BootInfo* g_boot = nullptr;
ZETON_MODEL(kernel) uint64_t g_usable_bytes = 0;
ZETON_MODEL(kernel) const char* g_event = "done"; // 這個 state 做完要送的事件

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

ZETON_STATE_TEXT(kernel, framebuffer) void st_framebuffer() {
    Framebuffer f = g_boot->framebuffer;
    if (f.base) f.base = reinterpret_cast<uint64_t>(mm::map_mmio(f.base, f.size, MemKind::WriteCombine));
    fb::init(f);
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
ZETON_STATE_ACTION(kernel, framebuffer, st_framebuffer)
ZETON_STATE_ACTION(kernel, ipc, st_ipc)
ZETON_STATE_ACTION(kernel, modules, st_modules)
ZETON_STATE_ACTION(kernel, statemap, st_statemap)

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
    arch::early_console_init(&bi->platform);
    if (const char* err = mm::init(bi, kernel_phys)) {
        klog::puts("\n[mm] FATAL: ");
        klog::puts(err);
        klog::puts("\n");
        arch::halt_forever();
    }
    arch::drop_low_mappings(mm::kImageBase - kernel_phys);
    g_boot = mm::boot();

    statemap::init(*g_boot); // 越早越好：之後任何一步故障都指得出 state
    trace::init(*g_boot);
    module::load_all(*g_boot); // 解析所有 *.scxml（含 kernel.scxml），還不輸出日誌

    if (scxml::Chart* k = module::chart("kernel")) {
        k->start(); // → console（動作：初始化主控台）
        for (int i = 0; i < 32 && !k->is("idle"); ++i) {
            const char* ev = g_event;
            g_event = "done";
            k->send(ev);
            module::run_pending();
        }
        if (k->is("panic")) {
            klog::line("kern", "PANIC (kernel.scxml)");
            arch::halt_forever();
        }
        if (!k->is("idle")) klog::line("kern", "kernel.scxml did not reach idle");
    } else {
        // 沒有 kernel.scxml：照預設順序
        st_console();
        klog::line("kern", "kernel.scxml missing, using built-in boot order");
        st_memory();
        st_framebuffer();
        st_ipc();
        st_modules();
        st_statemap();
    }

    // 下一階段（S2）：中斷控制器、計時器、kmod 可中斷、模組故障接 supervisor
    klog::line("kern", "init complete, idle");
    // idle：輪詢主機命令信箱（注入事件、熱重載）。有中斷之後改成 wfi / hlt 等待
    for (;;) {
        module::poll();
        arch::cpu_relax();
    }
}

void zeton::fatal_trap(Fault kind, const char* name, uint64_t code, uint64_t pc, uint64_t addr) {
    static const char* const kinds[] = {"read", "write", "exec", "illegal", "other"};
    static bool nested = false;
    if (nested) arch::halt_forever(); // 印的時候又出錯：不要無限重來
    nested = true;
    klog::puts("\n[trap] ");
    klog::puts(kinds[uint32_t(kind)]);
    klog::puts(" (");
    klog::puts(name);
    klog::puts(")  code=");
    klog::hex(code);
    klog::puts("  addr=");
    klog::hex(addr);
    klog::puts("\n[trap] pc ");
    statemap::describe(pc);
    if (scxml::Chart* k = module::chart("kernel")) {
        klog::puts("[trap] kernel state:");
        for (int i = 0; i < k->state_count(); ++i)
            if ((k->configuration() >> i & 1) && k->is_atomic(i)) { klog::puts(" "); klog::puts(k->state_id(i) ? k->state_id(i) : "?"); }
        klog::puts("\n");
    }
    klog::line("kern", "halted");
    arch::halt_forever();
}
