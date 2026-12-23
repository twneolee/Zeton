from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART9 = {
    # 1. 更新 sched.rs：新增 reset_and_respawn_current_thread() 供 #PF 處理器熱重啟違規服務！
    "kernel/src/arch/x86_64/sched.rs": r'''use core::arch::{asm, global_asm};
use core::ptr::{read_volatile, write_volatile};
use crate::arch::x86_64::vspace::switch_cr3;

const LAPIC_BASE: usize = 0xFEE0_0000;
const LAPIC_SVR: usize  = LAPIC_BASE + 0x0F0;
const LAPIC_EOI: usize  = LAPIC_BASE + 0x0B0;
const LAPIC_LVT_TIMER: usize = LAPIC_BASE + 0x320;
const LAPIC_TICR: usize = LAPIC_BASE + 0x380;
const LAPIC_TDCR: usize = LAPIC_BASE + 0x3E0;

pub const TIMER_VECTOR: u8 = 32;
pub const MAX_THREADS: usize = 3;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct InterruptFrame {
    pub r15: usize, pub r14: usize, pub r13: usize, pub r12: usize,
    pub r11: usize, pub r10: usize, pub r9: usize,  pub r8: usize,
    pub rbp: usize, pub rdi: usize, pub rsi: usize, pub rdx: usize,
    pub rcx: usize, pub rbx: usize, pub rax: usize,
    pub rip: usize, pub cs: usize,  pub rflags: usize, pub rsp: usize, pub ss: usize,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct ThreadControlBlock {
    pub frame: InterruptFrame,
    pub cr3: usize,
    pub init_entry: usize, // 保存初始進入點位址，供故障熱重啟 (Respawn) 使用！
    pub init_stack: usize, // 保存初始虛擬堆疊頂端位址
    pub restart_count: usize,
}

impl ThreadControlBlock {
    pub const fn empty() -> Self {
        Self {
            frame: InterruptFrame {
                r15: 0, r14: 0, r13: 0, r12: 0, r11: 0, r10: 0, r9: 0, r8: 0,
                rbp: 0, rdi: 0, rsi: 0, rdx: 0, rcx: 0, rbx: 0, rax: 0,
                rip: 0, cs: 0x23, rflags: 0x202, rsp: 0, ss: 0x1B,
            },
            cr3: 0,
            init_entry: 0,
            init_stack: 0,
            restart_count: 0,
        }
    }

    pub fn new_ring3(entry: usize, virtual_stack_top: usize, arg0: usize, pml4_pa: usize) -> Self {
        let mut tcb = Self::empty();
        tcb.frame.rip = entry;
        tcb.frame.cs = 0x23;
        tcb.frame.rflags = 0x202;
        tcb.frame.rsp = virtual_stack_top;
        tcb.frame.ss = 0x1B;
        tcb.frame.rdi = arg0;
        tcb.cr3 = pml4_pa;
        tcb.init_entry = entry;
        tcb.init_stack = virtual_stack_top;
        tcb
    }
}

#[no_mangle]
pub static mut TCB_LIST: [ThreadControlBlock; MAX_THREADS] = [ThreadControlBlock::empty(); MAX_THREADS];

#[no_mangle]
pub static mut CURRENT_TID: usize = 0;

pub unsafe fn init_tcb_pool(
    entries: [usize; MAX_THREADS],
    virtual_stacks: [usize; MAX_THREADS],
    args: [usize; MAX_THREADS],
    pml4_addrs: [usize; MAX_THREADS],
) {
    for i in 0..MAX_THREADS {
        TCB_LIST[i] = ThreadControlBlock::new_ring3(entries[i], virtual_stacks[i], args[i], pml4_addrs[i]);
    }
    CURRENT_TID = 0;
}

/// 故障自癒引擎：重置當前違規服務的暫存器與堆疊，並直接切換到下一個健康服務執行！
pub unsafe fn respawn_faulted_and_yield(fault_frame: *mut InterruptFrame) -> (usize, usize) {
    let fault_tid = CURRENT_TID;
    let tcb = &mut TCB_LIST[fault_tid];
    tcb.restart_count += 1;
    let count = tcb.restart_count;

    // 1. 將該服務恢復到全新初始狀態 (RDI = restart_count 告知服務這是熱重啟後的實例)
    *tcb = ThreadControlBlock::new_ring3(tcb.init_entry, tcb.init_stack, count, tcb.cr3);
    tcb.restart_count = count;

    // 2. 立即讓出 CPU 給下一個健康服務，不阻塞系統！
    CURRENT_TID = (CURRENT_TID + 1) % MAX_THREADS;
    *fault_frame = TCB_LIST[CURRENT_TID].frame;
    switch_cr3(TCB_LIST[CURRENT_TID].cr3);

    (fault_tid, count)
}

pub unsafe fn init_lapic_timer() {
    let svr = read_volatile(LAPIC_SVR as *const u32);
    write_volatile(LAPIC_SVR as *mut u32, svr | 0x1FF);
    write_volatile(LAPIC_TDCR as *mut u32, 0x3);
    write_volatile(LAPIC_LVT_TIMER as *mut u32, (1 << 17) | (TIMER_VECTOR as u32));
    write_volatile(LAPIC_TICR as *mut u32, 0x0040_0000);
}

#[inline(always)]
unsafe fn lapic_send_eoi() {
    write_volatile(LAPIC_EOI as *mut u32, 0);
}

extern "C" {
    pub fn apic_timer_irq_entry();
}

global_asm!(r#"
.section .text
.globl apic_timer_irq_entry
apic_timer_irq_entry:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov rdi, rsp
    call rust_schedule_next_with_cr3

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    iretq
"#);

#[no_mangle]
extern "C" fn rust_schedule_next_with_cr3(frame_ptr: *mut InterruptFrame) {
    unsafe {
        TCB_LIST[CURRENT_TID].frame = *frame_ptr;
        CURRENT_TID = (CURRENT_TID + 1) % MAX_THREADS;
        *frame_ptr = TCB_LIST[CURRENT_TID].frame;
        switch_cr3(TCB_LIST[CURRENT_TID].cr3);
        lapic_send_eoi();
    }
}
''',

    # 2. 更新 idt.rs：註冊 IDT Vector 14 (#PF Page Fault) 攔截器，讀取 CR2 並觸發自癒熱重啟！
    "kernel/src/arch/x86_64/idt.rs": r'''use core::arch::{asm, global_asm};
use crate::arch::x86_64::sched::{apic_timer_irq_entry, respawn_faulted_and_yield, InterruptFrame, TIMER_VECTOR};
use crate::kprintln;

const PAGE_FAULT_VECTOR: usize = 14; // IDT Vector 14 (#PF)

#[repr(C, packed)]
#[derive(Clone, Copy)]
struct IdtEntry {
    offset_low: u16,
    selector: u16,
    ist: u8,
    type_attr: u8,
    offset_mid: u16,
    offset_high: u32,
    zero: u32,
}

impl IdtEntry {
    const fn missing() -> Self {
        Self { offset_low: 0, selector: 0, ist: 0, type_attr: 0, offset_mid: 0, offset_high: 0, zero: 0 }
    }

    fn new_interrupt_gate(handler: usize) -> Self {
        Self {
            offset_low: handler as u16,
            selector: 0x08,
            ist: 0,
            type_attr: 0x8E, // Present(1) | DPL(0) | Interrupt Gate
            offset_mid: (handler >> 16) as u16,
            offset_high: (handler >> 32) as u32,
            zero: 0,
        }
    }
}

#[repr(C, packed)]
struct IdtPtr {
    limit: u16,
    base: u64,
}

static mut IDT: [IdtEntry; 256] = [IdtEntry::missing(); 256];

extern "C" {
    fn page_fault_entry();
}

pub unsafe fn init_idt() {
    IDT[PAGE_FAULT_VECTOR] = IdtEntry::new_interrupt_gate(page_fault_entry as usize);
    IDT[TIMER_VECTOR as usize] = IdtEntry::new_interrupt_gate(apic_timer_irq_entry as usize);

    let ptr = IdtPtr {
        limit: (core::mem::size_of::<[IdtEntry; 256]>() - 1) as u16,
        base: IDT.as_ptr() as u64,
    };
    asm!("lidt [{}]", in(reg) &ptr, options(readonly, nostack, preserves_flags));
}

// #PF 例外硬體會自動在 RIP 之前額外壓入一個 64-bit Error Code，
// 我們先將其彈出至暫存器後再組裝標準 InterruptFrame，方便直接進行熱重啟上下文切換！
global_asm!(r#"
.section .text
.globl page_fault_entry
page_fault_entry:
    # 1. 取出 CPU 自動壓入的 Page Fault Error Code 至 R15 暫存 (先保存原 R15)
    xchg r15, [rsp]     # 此刻 R15 = Error Code, [rsp] = 原始 R15
    push r14
    push r13
    push r12
    push r11
    push r10
    push r9
    push r8
    push rbp
    push rdi
    push rsi
    push rdx
    push rcx
    push rbx
    push rax

    # 2. 傳入 RDI = InterruptFrame 指標, RSI = Error Code 呼叫 Rust #PF 自癒處理器
    mov rdi, rsp
    mov rsi, r15
    call rust_page_fault_handler

    # 3. 已經切換至下一個健康服務的上下文，直接 pop 並 iretq 返回 Ring 3！
    pop rax
    pop rbx
    pop rcx
    pop rdx
    pop rsi
    pop rdi
    pop rbp
    pop r8
    pop r9
    pop r10
    pop r11
    pop r12
    pop r13
    pop r14
    pop r15
    iretq
"#);

#[no_mangle]
extern "C" fn rust_page_fault_handler(frame: *mut InterruptFrame, error_code: usize) {
    let fault_va: usize;
    let fault_rip: usize;
    unsafe {
        asm!("mov {}, cr2", out(reg) fault_va, options(nomem, nostack));
        fault_rip = (*frame).rip;
    }

    // 判斷是否為 User Space (bit 2 = 1) 觸發的頁表保護違規
    if (error_code & 0x4) != 0 {
        let (tid, respawn_cnt) = unsafe { respawn_faulted_and_yield(frame) };
        let svc_name = match tid {
            0 => "z-init",
            1 => "z-npud",
            2 => "z-agentd",
            _ => "Unknown",
        };
        kprintln!(
            "\n[🛡️ Kernel #PF 故障隔離] 攔截服務 '{}' 越界寫入唯讀頁！FaultVA={:#x}, RIP={:#x}, Err={:#x}",
            svc_name, fault_va, fault_rip, error_code
        );
        kprintln!(
            "[♻️  z-debugd/Microkernel] 已隔離並熱重啟 '{}' (第 {} 次重生)，其他服務毫髮無傷！\n",
            svc_name, respawn_cnt
        );
    } else {
        panic!("Kernel Mode Page Fault at VA={:#x}, RIP={:#x}, Err={:#x}", fault_va, fault_rip, error_code);
    }
}
''',

    # 3. 更新 kernel/src/main.rs：讓 z-agentd 在 Seq == 3 時刻意觸發越界寫入唯讀頁，驗證自癒重啟！
    "kernel/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::{asm, global_asm};
use core::panic::PanicInfo;
use core::ptr::{write_bytes, write_volatile};
use core::sync::atomic::{AtomicU64, AtomicU32, Ordering};

pub mod arch;

#[cfg(target_arch = "x86_64")]
global_asm!(include_str!("arch/x86_64/boot.S"));

#[cfg(target_arch = "aarch64")]
global_asm!(include_str!("arch/aarch64/boot.S"));

#[cfg(target_arch = "riscv64")]
global_asm!(include_str!("arch/riscv64/boot.S"));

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

#[repr(C)]
pub struct SharedTensorCell {
    pub seq: AtomicU64,
    pub sensor_payload: AtomicU32,
