#![no_std]
#![no_main]

use crate::hal::{ArchVSpace, CurrentArch};
use core::arch::global_asm;
use core::panic::PanicInfo;
use core::ptr::write_bytes;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64};

pub mod arch;
pub mod hal;
pub mod initrd_elf;
pub mod loader;
pub mod mm;
pub mod sched;
pub mod syscall_dispatch;

#[cfg(target_arch = "x86_64")]
global_asm!(include_str!("arch/x86_64/boot.S"));
#[cfg(target_arch = "aarch64")]
global_asm!(include_str!("arch/aarch64/boot.S"));
#[cfg(target_arch = "riscv64")]
global_asm!(include_str!("arch/riscv64/boot.S"));

include!(concat!(env!("OUT_DIR"), "/scxml_state_names.rs"));

#[macro_export]
macro_rules! kprint {
    ($($arg:tt)*) => ({
        use core::fmt::Write;
#[cfg(target_arch = "x86_64")] let _ = write!($crate::arch::x86_64::uart::EarlyCom1, $($arg)*);
#[cfg(target_arch = "aarch64")] let _ = write!($crate::arch::aarch64::uart::EarlyPl011, $($arg)*);
#[cfg(target_arch = "riscv64")] let _ = write!($crate::arch::riscv64::uart::EarlyUart, $($arg)*);
    });
}
#[macro_export]
macro_rules! kprintln { () => ($crate::kprint!("\n")); ($($arg:tt)*) => ($crate::kprint!("{}\n", format_args!($($arg)*))); }

unsafe fn clear_bss() {
    extern "C" {
        static mut sbss: u8;
        static mut ebss: u8;
    }
    let (s, e) = (&raw mut sbss as usize, &raw mut ebss as usize);
    if e > s {
        write_bytes(s as *mut u8, 0, e - s);
    }
}

#[repr(C, align(4096))]
pub struct TelemetryPage {
    pub last_states: [AtomicU16; 8],
    pub fault_pending: AtomicU32,
    pub fault_tid: AtomicU32,
    pub fault_state: AtomicU32,
    pub active_primary_tid: AtomicU32,
    pub primary_heartbeat: AtomicU64,
    pub next_boot_role_is_watcher: AtomicU32,
    pub kernel_live_updated: AtomicU32,
    pub quiet_logs: AtomicU32,
    pub inject_agent_fault: AtomicU32,
    pub kbd_head: AtomicU32,
    pub kbd_tail: AtomicU32,
    pub kbd_ring: [u8; 64],
}

pub static TELEMETRY_PAGE: TelemetryPage = TelemetryPage {
    last_states: [
        AtomicU16::new(0),
        AtomicU16::new(0),
        AtomicU16::new(0),
        AtomicU16::new(0),
        AtomicU16::new(0),
        AtomicU16::new(0),
        AtomicU16::new(0),
        AtomicU16::new(0),
    ],
    fault_pending: AtomicU32::new(0),
    fault_tid: AtomicU32::new(0),
    fault_state: AtomicU32::new(0),
    active_primary_tid: AtomicU32::new(0),
    primary_heartbeat: AtomicU64::new(0),
    next_boot_role_is_watcher: AtomicU32::new(0),
    kernel_live_updated: AtomicU32::new(0),
    quiet_logs: AtomicU32::new(0),
    inject_agent_fault: AtomicU32::new(0),
    kbd_head: AtomicU32::new(0),
    kbd_tail: AtomicU32::new(0),
    kbd_ring: [0; 64],
};

#[repr(C, align(4096))]
struct AlignedPage([u8; 4096]);
static mut PRIVATE_STACKS: [AlignedPage; 5] = [AlignedPage([0; 4096]); 5];
static mut SHARED_TENSOR_PAGE: AlignedPage = AlignedPage([0; 4096]);

#[cfg(target_arch = "riscv64")]
static mut RV64_TRAP_STACK: [u8; 16384] = [0; 16384];

fn kernel_common_main(
    arch_name: &str,
    initrd_pa: usize,
    elf_alloc_pa: usize,
    heap_pool_pa: usize,
) -> ! {
    kprintln!("==========================================================");
    kprintln!("  ZeroN OS — Dynamic VMM (brk/mmap) Microkernel (v0.1.0)");
    kprintln!("==========================================================");
    kprintln!("[Arch] Target ISA : {}", arch_name);

    // 初始化 64MB 位圖實體頁框分配與回收器
    mm::init_global_frame_allocator(heap_pool_pa);
    kprintln!(
        "[MM    ] 位圖實體頁框回收器就緒 (Pool Base={:#x}, 64MB)",
        heap_pool_pa
    );

    unsafe {
        let (shm_pa, telem_pa) = (
            &raw const SHARED_TENSOR_PAGE as usize,
            &raw const TELEMETRY_PAGE as usize,
        );

        let vs_za = CurrentArch::create_process_vspace(
            &raw const PRIVATE_STACKS[0] as usize,
            shm_pa,
            telem_pa,
            true,
        );
        let vs_np = CurrentArch::create_process_vspace(
            &raw const PRIVATE_STACKS[1] as usize,
            shm_pa,
            telem_pa,
            true,
        );
        let vs_ag = CurrentArch::create_process_vspace(
            &raw const PRIVATE_STACKS[2] as usize,
            shm_pa,
            telem_pa,
            false,
        );
        let vs_zb = CurrentArch::create_process_vspace(
            &raw const PRIVATE_STACKS[3] as usize,
            shm_pa,
            telem_pa,
            true,
        );
        let vs_sh = CurrentArch::create_process_vspace(
            &raw const PRIVATE_STACKS[4] as usize,
            shm_pa,
            telem_pa,
            false,
        );

        let mut alloc = loader::CrossArchPhysAlloc::new(elf_alloc_pa);
        let e_za =
            loader::load_elf_into_vspace::<CurrentArch>(initrd_pa, "z-init", vs_za, &mut alloc)
                .unwrap();
        let e_np =
            loader::load_elf_into_vspace::<CurrentArch>(initrd_pa, "z-npud", vs_np, &mut alloc)
                .unwrap();
        let e_ag =
            loader::load_elf_into_vspace::<CurrentArch>(initrd_pa, "z-agentd", vs_ag, &mut alloc)
                .unwrap();
        let e_zb =
            loader::load_elf_into_vspace::<CurrentArch>(initrd_pa, "z-init", vs_zb, &mut alloc)
                .unwrap();
        let e_sh =
            loader::load_elf_into_vspace::<CurrentArch>(initrd_pa, "z-shell", vs_sh, &mut alloc)
                .unwrap();

        let entries = [e_za, e_np, e_ag, e_zb, e_sh];
        let v_stack = 0x0000_7000_0000 + 4096;
        let roots = [vs_za, vs_np, vs_ag, vs_zb, vs_sh];

        sched::init_unified_scheduler(
            entries,
            [v_stack; 5],
            [0, 1, 2, 3, 4],
            roots,
            [0, 0, 0, 0, 0],
        );

        #[cfg(target_arch = "x86_64")]
        {
            arch::x86_64::sched::init_tcb_pool(
                entries,
                [v_stack; 5],
                [0, 1, 2, 3, 4],
                roots,
                [0, 0, 0, 0, 0],
            );
            if arch::x86_64::smp::boot_all_aps() >= 2 {
                arch::x86_64::sched::TCB_LIST[1].pinned_cpu = 1;
                sched::UNIFIED_TCB_POOL[1].pinned_cpu = 1;
            }
            arch::x86_64::sched::init_lapic_timer();
            CurrentArch::switch_vspace(vs_za);
            arch::x86_64::syscall::enter_ring3_process(entries[0], v_stack, 0);
        }

        #[cfg(target_arch = "aarch64")]
        {
            CurrentArch::switch_vspace(vs_za);
            arch::aarch64::exception::enter_el0_process(entries[0], v_stack, 0);
        }

        #[cfg(target_arch = "riscv64")]
        {
            CurrentArch::switch_vspace(vs_za);
            arch::riscv64::trap::enter_umode_process(entries[0], v_stack, 0);
        }
    }
}

#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn init_kernel(mb2_info: usize) -> ! {
    unsafe {
        clear_bss();
        arch::x86_64::uart::EarlyCom1::init();
        arch::x86_64::idt::init_idt();
        arch::x86_64::keyboard::init_ps2_keyboard();
        arch::x86_64::syscall::init_syscall_for_cpu(0);
        let (initrd_pa, _) = initrd_elf::find_mb2_initrd(mb2_info).expect("Missing -initrd");
        kernel_common_main(
            "x86_64 (Dynamic brk/mmap + Frame GC)",
            initrd_pa,
            0x0200_0000,
            0x0400_0000,
        );
    }
}

#[cfg(target_arch = "aarch64")]
#[no_mangle]
pub extern "C" fn init_kernel(_dtb: usize) -> ! {
    unsafe {
        clear_bss();
        arch::aarch64::exception::init_exceptions_and_gic();
        arch::aarch64::mmu::init_mmu_registers();
        kernel_common_main(
            "ARM64 (Dynamic brk/mmap + Frame GC)",
            0x4800_0000,
            0x4A00_0000,
            0x4C00_0000,
        );
    }
}

#[cfg(target_arch = "riscv64")]
#[no_mangle]
pub extern "C" fn init_kernel(hart_id: usize, _dtb: usize) -> ! {
    unsafe {
        clear_bss();
        let trap_sp = (&raw const RV64_TRAP_STACK as usize) + 16384;
        arch::riscv64::trap::init_traps_and_timer(trap_sp);
        kernel_common_main(
            "RISC-V 64 (Dynamic brk/mmap + Frame GC)",
            0x8800_0000,
            0x8A00_0000,
            0x8C00_0000,
        );
    }
}

#[panic_handler]
fn panic(info: &PanicInfo) -> ! {
    kprintln!("[PANIC] {}", info);
    loop {}
}
