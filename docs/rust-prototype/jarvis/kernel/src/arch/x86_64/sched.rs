use crate::arch::x86_64::vspace::switch_cr3;
use core::arch::{asm, global_asm};
use core::ptr::{read_volatile, write_volatile};

const LAPIC_BASE: usize = 0xFEE0_0000;
const LAPIC_SVR: usize = LAPIC_BASE + 0x0F0;
const LAPIC_EOI: usize = LAPIC_BASE + 0x0B0;
const LAPIC_LVT_TIMER: usize = LAPIC_BASE + 0x320;
const LAPIC_TICR: usize = LAPIC_BASE + 0x380;
const LAPIC_TDCR: usize = LAPIC_BASE + 0x3E0;

pub const TIMER_VECTOR: u8 = 32;
pub const MAX_THREADS: usize = 5;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum ThreadState {
    Ready,
    Faulted,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct InterruptFrame {
    pub r15: usize,
    pub r14: usize,
    pub r13: usize,
    pub r12: usize,
    pub r11: usize,
    pub r10: usize,
    pub r9: usize,
    pub r8: usize,
    pub rbp: usize,
    pub rdi: usize,
    pub rsi: usize,
    pub rdx: usize,
    pub rcx: usize,
    pub rbx: usize,
    pub rax: usize,
    pub rip: usize,
    pub cs: usize,
    pub rflags: usize,
    pub rsp: usize,
    pub ss: usize,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct ThreadControlBlock {
    pub frame: InterruptFrame,
    pub cr3: usize,
    pub init_entry: usize,
    pub init_stack: usize,
    pub restart_count: usize,
    pub pinned_cpu: usize,
    pub state: ThreadState,
}

impl ThreadControlBlock {
    pub const fn empty() -> Self {
        Self {
            frame: InterruptFrame {
                r15: 0,
                r14: 0,
                r13: 0,
                r12: 0,
                r11: 0,
                r10: 0,
                r9: 0,
                r8: 0,
                rbp: 0,
                rdi: 0,
                rsi: 0,
                rdx: 0,
                rcx: 0,
                rbx: 0,
                rax: 0,
                rip: 0,
                cs: 0x23,
                rflags: 0x202,
                rsp: 0,
                ss: 0x1B,
            },
            cr3: 0,
            init_entry: 0,
            init_stack: 0,
            restart_count: 0,
            pinned_cpu: 0,
            state: ThreadState::Ready,
        }
    }
    pub fn new_ring3(entry: usize, stack_top: usize, arg0: usize, pml4: usize, cpu: usize) -> Self {
        let mut t = Self::empty();
        t.frame.rip = entry;
        t.frame.rsp = stack_top;
        t.frame.rdi = arg0;
        t.cr3 = pml4;
        t.init_entry = entry;
        t.init_stack = stack_top;
        t.pinned_cpu = cpu;
        t
    }
}

#[no_mangle]
pub static mut TCB_LIST: [ThreadControlBlock; MAX_THREADS] =
    [ThreadControlBlock::empty(); MAX_THREADS];
#[no_mangle]
pub static mut CURRENT_TID: usize = 0;

pub unsafe fn init_tcb_pool(
    e: [usize; 5],
    s: [usize; 5],
    a: [usize; 5],
    p: [usize; 5],
    c: [usize; 5],
) {
    for i in 0..MAX_THREADS {
        TCB_LIST[i] = ThreadControlBlock::new_ring3(e[i], s[i], a[i], p[i], c[i]);
    }
    CURRENT_TID = 0;
}
unsafe fn next_ready_bsp_tid(cur: usize) -> usize {
    for step in 1..=MAX_THREADS {
        let cand = (cur + step) % MAX_THREADS;
        if TCB_LIST[cand].pinned_cpu == 0 && TCB_LIST[cand].state == ThreadState::Ready {
            return cand;
        }
    }
    4
}

pub unsafe fn freeze_faulted_and_yield(fault_frame: *mut InterruptFrame) -> usize {
    let fault_tid = CURRENT_TID;
    TCB_LIST[fault_tid].state = ThreadState::Faulted;
    CURRENT_TID = next_ready_bsp_tid(fault_tid);
    *fault_frame = TCB_LIST[CURRENT_TID].frame;
    switch_cr3(TCB_LIST[CURRENT_TID].cr3);
    fault_tid
}

pub unsafe fn supervisor_respawn_tcb(target_tid: usize, new_arg0: usize) {
    if target_tid < MAX_THREADS {
        let old = TCB_LIST[target_tid];
        let mut fresh = ThreadControlBlock::new_ring3(
            old.init_entry,
            old.init_stack,
            new_arg0,
            old.cr3,
            old.pinned_cpu,
        );
        fresh.restart_count = old.restart_count + 1;
        TCB_LIST[target_tid] = fresh;
    }
}

pub unsafe fn init_lapic_timer() {
    let svr = read_volatile(LAPIC_SVR as *const u32);
    write_volatile(LAPIC_SVR as *mut u32, svr | 0x1FF);
    write_volatile(LAPIC_TDCR as *mut u32, 0x3);
    write_volatile(
        LAPIC_LVT_TIMER as *mut u32,
        (1 << 17) | (TIMER_VECTOR as u32),
    );
    write_volatile(LAPIC_TICR as *mut u32, 0x0030_0000);
}

pub unsafe fn quiesce_lapic_timer() {
    let lvt = read_volatile(LAPIC_LVT_TIMER as *const u32);
    write_volatile(LAPIC_LVT_TIMER as *mut u32, lvt | (1 << 16));
}

#[inline(always)]
unsafe fn lapic_send_eoi() {
    write_volatile(LAPIC_EOI as *mut u32, 0);
}

extern "C" {
    pub fn apic_timer_irq_entry();
}

global_asm!(
    r#"
.section .text
.globl apic_timer_irq_entry
apic_timer_irq_entry:
push rax; push rbx; push rcx; push rdx; push rsi; push rdi; push rbp
push r8;  push r9;  push r10; push r11; push r12; push r13; push r14; push r15
    mov rdi, rsp
    call rust_schedule_next_with_cr3
pop r15; pop r14; pop r13; pop r12; pop r11; pop r10; pop r9; pop r8
pop rbp; pop rdi; pop rsi; pop rdx; pop rcx; pop rbx; pop rax
    iretq
"#
);

#[no_mangle]
extern "C" fn rust_schedule_next_with_cr3(frame_ptr: *mut InterruptFrame) {
    unsafe {
        if TCB_LIST[CURRENT_TID].state == ThreadState::Ready {
            TCB_LIST[CURRENT_TID].frame = *frame_ptr;
        }
        CURRENT_TID = next_ready_bsp_tid(CURRENT_TID);
        *frame_ptr = TCB_LIST[CURRENT_TID].frame;
        switch_cr3(TCB_LIST[CURRENT_TID].cr3);
        lapic_send_eoi();
    }
}
