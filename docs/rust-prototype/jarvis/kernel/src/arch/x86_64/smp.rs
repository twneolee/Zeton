use crate::arch::x86_64::sched::TCB_LIST;
use crate::arch::x86_64::syscall::{enter_ring3_process, init_syscall_for_cpu};
use crate::arch::x86_64::vspace::switch_cr3;
use crate::kprintln;
use core::arch::{asm, global_asm};
use core::ptr::{copy_nonoverlapping, read_volatile, write_volatile};
use core::sync::atomic::{AtomicUsize, Ordering};

global_asm!(include_str!("ap_trampoline.S"));

const LAPIC_BASE: usize = 0xFEE0_0000;
const LAPIC_ID: usize = LAPIC_BASE + 0x020;
const LAPIC_ICR_LOW: usize = LAPIC_BASE + 0x300;
const LAPIC_ICR_HI: usize = LAPIC_BASE + 0x310;

static ONLINE_CPUS: AtomicUsize = AtomicUsize::new(1);
static mut AP_STACKS: [[u8; 16384]; 16] = [[0; 16384]; 16];

extern "C" {
    static ap_trampoline_start: u8;
    static ap_trampoline_end: u8;
}

fn delay(c: usize) {
    for _ in 0..c {
        unsafe {
            asm!("pause");
        }
    }
}
pub fn current_cpu_id() -> usize {
    unsafe { (read_volatile(LAPIC_ID as *const u32) >> 24) as usize }
}

pub unsafe fn boot_all_aps() -> usize {
    let len =
        (&ap_trampoline_end as *const u8 as usize) - (&ap_trampoline_start as *const u8 as usize);
    copy_nonoverlapping(&ap_trampoline_start as *const u8, 0x8000 as *mut u8, len);
    let cr3: usize;
    asm!("mov {}, cr3", out(reg) cr3);
    write_volatile(0x8F00 as *mut u32, cr3 as u32);
    write_volatile(0x8F08 as *mut u64, (&raw const AP_STACKS as usize) as u64);
    write_volatile(0x8F10 as *mut u64, ap_rust_entry as usize as u64);

    write_volatile(LAPIC_ICR_HI as *mut u32, 0);
    write_volatile(LAPIC_ICR_LOW as *mut u32, 0x000C_4500);
    delay(5_000_000);
    for _ in 0..2 {
        write_volatile(LAPIC_ICR_HI as *mut u32, 0);
        write_volatile(LAPIC_ICR_LOW as *mut u32, 0x000C_4608);
        delay(1_000_000);
    }
    delay(5_000_000);
    let total = ONLINE_CPUS.load(Ordering::Acquire);
    kprintln!("[SMP  ] 多核無鎖喚醒完成！目前在線核心數: {} Cores", total);
    total
}

#[no_mangle]
pub extern "C" fn ap_rust_entry() -> ! {
    let cpu_id = current_cpu_id();
    unsafe {
        init_syscall_for_cpu(cpu_id);
    }
    ONLINE_CPUS.fetch_add(1, Ordering::AcqRel);
    kprintln!(
        "[SMP  ] AP Core #{} 上線並完成 swapgs Per-CPU 系統呼叫堆疊隔離！",
        cpu_id
    );
    if cpu_id == 1 {
        unsafe {
            let npu = TCB_LIST[1];
            switch_cr3(npu.cr3);
            enter_ring3_process(npu.init_entry, npu.init_stack, 0);
        }
    }
    loop {
        unsafe {
            asm!("hlt");
        }
    }
}
