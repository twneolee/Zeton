#![no_std]
#![no_main]

use core::arch::global_asm;
use core::panic::PanicInfo;
use core::ptr::write_bytes;

#[macro_use]
mod arch {
    pub mod riscv64 {
        pub mod uart;
    }
}

global_asm!(include_str!("arch/riscv64/boot.S"));

/// 跨架構 64-bit Fastpath IPC 暫存器視圖 (64 Bytes = 1 Cache Line)
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct FastpathIpcRegs {
    pub tag: usize,         // 訊息類型與權能標籤
    pub buffer_id: usize,   // z-tensor-pool 共享緩衝區槽位 ID
    pub offset: usize,      // 資料起始偏移量
    pub byte_len: usize,    // 張量位元組長度
    pub shape_0: usize,     // 維度資訊 (例如 Batch / Channel)
    pub shape_1: usize,     // 維度資訊 (例如 Height / SeqLen)
    pub timestamp_ns: usize,// 硬體奈秒時間戳
    pub flags: usize,       // 優先權與 Deadline 旗標
}

/// 清零 .bss 未初始化全域變數區
unsafe fn clear_bss() {
    extern "C" {
        fn sbss();
        fn ebss();
    }
    let start = sbss as usize;
    let end = ebss as usize;
    write_bytes(start as *mut u8, 0, end - start);
}

#[no_mangle]
pub extern "C" fn init_kernel(hart_id: usize, dtb_addr: usize) -> ! {
    unsafe {
        clear_bss();
    }

    kprintln!("==========================================");
    kprintln!("  ZeroN OS (64-bit AI-Native Microkernel) ");
    kprintln!("  Zero Kernel Bloat. Infinite Intelligence");
    kprintln!("==========================================");
    kprintln!("[Boot] Primary Hart ID : {}", hart_id);
    kprintln!("[Boot] Device Tree Addr: {:#x}", dtb_addr);
    kprintln!("[Init] Fastpath IPC Regs Size: {} bytes", core::mem::size_of::<FastpathIpcRegs>());
    kprintln!("[Init] Preparing BootInfo & Capabilities for z-init...");
    kprintln!("[Ready] Microkernel entering passive arbitration mode.");

    loop {
        unsafe {
            core::arch::asm!("wfi");
        }
    }
}

#[panic_handler]
fn panic(info: &PanicInfo) -> ! {
    kprintln!("[KERNEL PANIC] {}", info);
    loop {
        unsafe {
            core::arch::asm!("wfi");
        }
    }
}
