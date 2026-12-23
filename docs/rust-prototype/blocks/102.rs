#![no_std]
#![no_main]

use core::arch::global_asm;
use core::panic::PanicInfo;
use core::ptr::write_bytes;

pub mod arch;

// 依據目標架構自動嵌入對應的早期啟動組合語言 (boot.S)
#[cfg(target_arch = "x86_64")]
global_asm!(include_str!("arch/x86_64/boot.S"));

#[cfg(target_arch = "aarch64")]
global_asm!(include_str!("arch/aarch64/boot.S"));

#[cfg(target_arch = "riscv64")]
global_asm!(include_str!("arch/riscv64/boot.S"));

/// 跨三架構統一的核心早期列印宏 (自動路由至 COM1 / PL011 / NS16550)
#[macro_export]
macro_rules! kprint {
    ($($arg:tt)*) => ({
        use core::fmt::Write;
        #[cfg(target_arch = "x86_64")]
        let _ = write!($crate::arch::x86_64::uart::EarlyCom1, $($arg)*);

        #[cfg(target_arch = "aarch64")]
        let _ = write!($crate::arch::aarch64::uart::EarlyPl011, $($arg)*);

        #[cfg(target_arch = "riscv64")]
        let _ = write!($crate::arch::riscv64::uart::EarlyUart, $($arg)*);
    });
}

#[macro_export]
macro_rules! kprintln {
    () => ($crate::kprint!("\n"));
    ($($arg:tt)*) => ($crate::kprint!("{}\n", format_args!($($arg)*)));
}

/// 清零 .bss 未初始化全域變數區（由連結腳本提供 sbss 與 ebss 邊界符號）
unsafe fn clear_bss() {
    extern "C" {
        static mut sbss: u8;
        static mut ebss: u8;
    }
    let start = &raw mut sbss as usize;
    let end = &raw mut ebss as usize;
    if end > start {
        write_bytes(start as *mut u8, 0, end - start);
    }
}

/// 跨平台微核心通用初始化邏輯（所有架構完成早期啟動後皆會跳入此函式）
fn kernel_common_main(arch_name: &str, boot_arg0: usize, boot_arg1: usize) -> ! {
    unsafe {
        // 1. 初始化早期中斷向量表 (IDT / VBAR_EL1 / stvec) 與極速系統呼叫通道 (MSR / SVC / ECALL)
        arch::early_hardware_init(0x90000);
    }

    kprintln!("==========================================================");
    kprintln!("  ZeroN OS — Pure 64-bit AI-Native Microkernel (v0.1.0)");
    kprintln!("  Zero Kernel Bloat. Infinite Edge Intelligence.");
    kprintln!("==========================================================");
    kprintln!("[Arch] Target ISA      : {}", arch_name);
    kprintln!("[Boot] Boot Arg0 / Arg1: {:#x} / {:#x}", boot_arg0, boot_arg1);
    kprintln!("[HAL ] Syscall & Trap  : Initialized (64B Fastpath IPC Ready)");
    kprintln!("[MMU ] Page Tables     : Kernel High-Half & User Low-Half Isolated");
    kprintln!("[Init] Ready to drop privilege and launch SCXML z-init...");

    // 當完整 InitRD 映像掛載就緒後，取消下方註解即可降級進入 User Space 啟動 z-init：
    // unsafe {
    //     arch::jump_to_user_space(ZINIT_ENTRY_VA, ZINIT_STACK_VA, BOOT_INFO_VA);
    // }

    kprintln!("[Idle] Microkernel entering passive arbitration loop.");
    loop {
        halt_cpu();
    }
}

/// x86_64 進入點：接收 Multiboot2 Info 指標 (RDI)
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn init_kernel(mb2_info_addr: usize) -> ! {
    unsafe { clear_bss(); }
    kernel_common_main("x86_64 (Long Mode)", mb2_info_addr, 0);
}

/// Legacy BIOS 32->64 跳轉專用進入點（若從 bios_stage1.S 載入至 0x10000 啟動）
#[cfg(target_arch = "x86_64")]
#[no_mangle]
#[link_section = ".text.bios_entry"]
pub extern "C" fn bios_kernel_entry() -> ! {
    unsafe { clear_bss(); }
    // 讀取 bios_stage1.S 透過 VBE INT 0x10 寫入 0x0528 的 Framebuffer 實體基底位址
    let vbe_fb_paddr = unsafe { *(0x0528 as *const u32) } as usize;
    kernel_common_main("x86_64 (Legacy BIOS VBE Mode)", vbe_fb_paddr, 0);
}

/// ARM64 (aarch64) 進入點：接收 Device Tree (.dtb) 指標 (x0)
#[cfg(target_arch = "aarch64")]
#[no_mangle]
pub extern "C" fn init_kernel(dtb_addr: usize) -> ! {
    unsafe { clear_bss(); }
    kernel_common_main("ARM64 / AArch64 (EL1)", dtb_addr, 0);
}

/// RISC-V 64 進入點：接收 OpenSBI 傳入的 Hart ID (a0) 與 Device Tree 指標 (a1)
#[cfg(target_arch = "riscv64")]
#[no_mangle]
pub extern "C" fn init_kernel(hart_id: usize, dtb_addr: usize) -> ! {
    unsafe { clear_bss(); }
    kernel_common_main("RISC-V 64 / RV64GC (S-Mode)", hart_id, dtb_addr);
}

#[inline(always)]
fn halt_cpu() {
    unsafe {
        #[cfg(target_arch = "x86_64")]
        core::arch::asm!("hlt");

        #[cfg(target_arch = "aarch64")]
        core::arch::asm!("wfe");

        #[cfg(target_arch = "riscv64")]
        core::arch::asm!("wfi");
    }
}

#[panic_handler]
fn panic(info: &PanicInfo) -> ! {
    kprintln!("[KERNEL PANIC] {}", info);
    loop {
        halt_cpu();
    }
}
