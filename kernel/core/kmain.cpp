// Zeton kernel — C++ 進入點：只做狀態圖載入以前的事，之後交給 class kernel（kernel.cpp）
//
// 狀態圖原文在 BootInfo 的模組記憶體裡，要有正式頁表才讀得到，所以 mm::init 在這裡做。
#include "kernel.h"
#include <zeton/arch.h>
#include <zeton/boot_info.h>
#include <zeton/framebuffer.h>
#include <zeton/klog.h>
#include <zeton/mm.h>
#include <zeton/statemap_lookup.h>
#include <zeton/thread.h>
#include <zeton/trace_out.h>

using namespace zeton;

extern "C" void (*__init_array_start[])();
extern "C" void (*__init_array_end[])();

static void run_global_constructors() {
    for (auto* f = __init_array_start; f != __init_array_end; ++f) (*f)();
}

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
    const BootInfo& boot = *mm::boot();
    Framebuffer f = boot.framebuffer; // 越早越好：之後停機時螢幕上看得到原因
    if (f.base) f.base = reinterpret_cast<uint64_t>(mm::map_mmio(f.base, f.size, MemKind::WriteCombine));
    fb::init(f);
    if (klog::collecting()) klog::to_screen();

    statemap::init(boot); // 越早越好：之後任何一步故障都指得出 state
    trace::init(boot);
    kernel_run(boot);
}
