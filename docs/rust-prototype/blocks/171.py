from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART12 = {
    # 1. 更新 ap_trampoline.S：AP 核心直接讀取自身硬體 Local APIC ID，無鎖計算獨立堆疊位址 (0x8F08 + apic_id * 16KB)！
    "kernel/src/arch/x86_64/ap_trampoline.S": r'''.section .rodata
.globl ap_trampoline_start
.globl ap_trampoline_end
.align 16

ap_trampoline_start:
.code16
    cli
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss

    lgdt (0x8000 + ap_gdt32_ptr - ap_trampoline_start)

    mov %cr0, %eax
    or $0x01, %eax
    mov %eax, %cr0

    ljmp $0x08, $(0x8000 + ap_pm32 - ap_trampoline_start)

.code32
ap_pm32:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss

    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4

    mov (0x8F00), %eax
    mov %eax, %cr3

    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr

    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0

    lgdt (0x8000 + ap_gdt64_ptr - ap_trampoline_start)
    ljmp $0x08, $(0x8000 + ap_lm64 - ap_trampoline_start)

.code64
ap_lm64:
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss

    # 1. 直接從 Local APIC ID 暫存器 (0xFEE00020 bits [31:24]) 讀取自身硬體編號
    mov $0xFEE00020, %rax
    mov (%rax), %ecx
    shr $24, %ecx                   # ECX = apic_id (1, 2, 3, ...)

    # 2. 無鎖計算專屬堆疊頂端: RSP = AP_STACKS_BASE (0x8F08) + apic_id * 16384
    shl $14, %rcx                   # apic_id * 16384
    mov (0x8F08), %rsp
    add %rcx, %rsp

    # 3. 跳轉進入 Rust AP 主入口
    mov (0x8F10), %rax
    call *%rax

1:  hlt
    jmp 1b

.align 8
ap_gdt32:
    .quad 0x0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
ap_gdt32_ptr:
    .word . - ap_gdt32 - 1
    .long (0x8000 + ap_gdt32 - ap_trampoline_start)

.align 8
ap_gdt64:
    .quad 0x0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
ap_gdt64_ptr:
    .word . - ap_gdt64 - 1
    .quad (0x8000 + ap_gdt64 - ap_trampoline_start)

ap_trampoline_end:
''',

    # 2. 更新 sched.rs：支援按 CPU 核心數動態調整單核輪轉列表（Core 0 專跑 z-init 與 z-agentd）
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
    pub init_entry: usize,
    pub init_stack: usize,
    pub restart_count: usize,
    pub pinned_cpu: usize, // 綁定的硬體核心 ID (0 = BSP, 1 = AP Core #1)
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
            pinned_cpu: 0,
        }
    }

    pub fn new_ring3(entry: usize, virtual_stack_top: usize, arg0: usize, pml4_pa: usize, cpu: usize) -> Self {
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
        tcb.pinned_cpu = cpu;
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
    pinned_cpus: [usize; MAX_THREADS],
) {
    for i in 0..MAX_THREADS {
        TCB_LIST[i] = ThreadControlBlock::new_ring3(entries[i], virtual_stacks[i], args[i], pml4_addrs[i], pinned_cpus[i]);
    }
    CURRENT_TID = 0;
}

/// 尋找下一個綁定在 BSP (Core 0) 上的健康服務
unsafe fn next_bsp_tid(cur: usize) -> usize {
    for step in 1..=MAX_THREADS {
        let cand = (cur + step) % MAX_THREADS;
        if TCB_LIST[cand].pinned_cpu == 0 {
            return cand;
        }
    }
    cur
}

pub unsafe fn respawn_faulted_and_yield(fault_frame: *mut InterruptFrame) -> (usize, usize) {
    let fault_tid = CURRENT_TID;
    let tcb = &mut TCB_LIST[fault_tid];
    tcb.restart_count += 1;
    let count = tcb.restart_count;

    *tcb = ThreadControlBlock::new_ring3(tcb.init_entry, tcb.init_stack, count, tcb.cr3, tcb.pinned_cpu);
    tcb.restart_count = count;

    CURRENT_TID = next_bsp_tid(fault_tid);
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
        CURRENT_TID = next_bsp_tid(CURRENT_TID);
        *frame_ptr = TCB_LIST[CURRENT_TID].frame;
        switch_cr3(TCB_LIST[CURRENT_TID].cr3);
        lapic_send_eoi();
    }
}
''',

    # 3. 更新 smp.rs：支持最多 16 核無鎖獨立堆疊分配，並讓 Core 1 專屬綁定執行 z-npud！
    "kernel/src/arch/x86_64/smp.rs": r'''use core::arch::{asm, global_asm};
use core::ptr::{copy_nonoverlapping, read_volatile, write_volatile};
use core::sync::atomic::{AtomicUsize, Ordering};
use crate::arch::x86_64::sched::TCB_LIST;
use crate::arch::x86_64::syscall::enter_ring3_process;
use crate::arch::x86_64::vspace::switch_cr3;
use crate::kprintln;

global_asm!(include_str!("ap_trampoline.S"));

const LAPIC_BASE: usize    = 0xFEE0_0000;
const LAPIC_ID: usize      = LAPIC_BASE + 0x020;
const LAPIC_ICR_LOW: usize = LAPIC_BASE + 0x300;
const LAPIC_ICR_HI: usize  = LAPIC_BASE + 0x310;

const TRAMPOLINE_PA: usize = 0x8000;
const MAILBOX_PML4: usize  = 0x8F00;
const MAILBOX_STACK: usize = 0x8F08;
const MAILBOX_ENTRY: usize = 0x8F10;

static ONLINE_CPUS: AtomicUsize = AtomicUsize::new(1);
/// 預留最多 16 顆核心的獨立 16KB 核心堆疊，每個 AP 透過 `apic_id * 16384` 無鎖存取！
static mut AP_STACKS: [[u8; 16384]; 16] = [[0; 16384]; 16];

extern "C" {
    static ap_trampoline_start: u8;
    static ap_trampoline_end: u8;
}

fn delay_cycles(count: usize) {
    for _ in 0..count {
        unsafe { asm!("pause"); }
    }
}

pub fn current_cpu_id() -> usize {
    unsafe { (read_volatile(LAPIC_ID as *const u32) >> 24) as usize }
}

pub fn online_cpu_count() -> usize {
    ONLINE_CPUS.load(Ordering::Acquire)
}

pub unsafe fn boot_all_aps() -> usize {
    let start_ptr = &ap_trampoline_start as *const u8;
    let end_ptr = &ap_trampoline_end as *const u8;
    let len = end_ptr as usize - start_ptr as usize;

    copy_nonoverlapping(start_ptr, TRAMPOLINE_PA as *mut u8, len);

    let cr3: usize;
    asm!("mov {}, cr3", out(reg) cr3);
    write_volatile(MAILBOX_PML4 as *mut u32, cr3 as u32);
    // 寫入 AP_STACKS 基底位址，組語會自動加上 `apic_id * 16384`
    write_volatile(MAILBOX_STACK as *mut u64, (&raw const AP_STACKS as usize) as u64);
    write_volatile(MAILBOX_ENTRY as *mut u64, ap_rust_entry as usize as u64);

    // 廣播 INIT IPI
    write_volatile(LAPIC_ICR_HI as *mut u32, 0);
    write_volatile(LAPIC_ICR_LOW as *mut u32, 0x000C_4500);
    delay_cycles(5_000_000);

    // 連續發送兩次 SIPI (Vector 0x08 -> 0x8000)
    for _ in 0..2 {
        write_volatile(LAPIC_ICR_HI as *mut u32, 0);
        write_volatile(LAPIC_ICR_LOW as *mut u32, 0x000C_4608);
        delay_cycles(1_000_000);
    }

    delay_cycles(5_000_000);
    let total = ONLINE_CPUS.load(Ordering::Acquire);
    kprintln!("[SMP  ] 多核無鎖喚醒完成！目前系統在線核心總數: {} Cores", total);
    total
}

#[no_mangle]
pub extern "C" fn ap_rust_entry() -> ! {
    let cpu_id = current_cpu_id();
    ONLINE_CPUS.fetch_add(1, Ordering::AcqRel);
    kprintln!("[SMP  ] AP Core #{} 已成功上線 (64-bit Long Mode Ready)！", cpu_id);

    // 若為 AP Core #1，直接專屬綁定並啟動 Ring 3 的 z-npud (TID=1) 獨立推論引擎！
    if cpu_id == 1 {
        unsafe {
            let npu_tcb = TCB_LIST[1];
            kprintln!("[Affinity] Core #1 專屬綁定 'z-npud' (CR3={:#x})，進入 Ring 3 專職 AI 推論！", npu_tcb.cr3);
            switch_cr3(npu_tcb.cr3);
