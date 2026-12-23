from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART6 = {
    # 1. Local APIC Timer + Round-Robin TCB 搶佔式排程器 (kernel/src/arch/x86_64/sched.rs)
    "kernel/src/arch/x86_64/sched.rs": r'''use core::arch::{asm, global_asm};
use core::ptr::{read_volatile, write_volatile};

/// x86_64 Local APIC 預設 MMIO 實體基底位址 (已在 boot.S 映射前 1GB)
const LAPIC_BASE: usize = 0xFEE0_0000;
const LAPIC_SVR: usize  = LAPIC_BASE + 0x0F0; // Spurious Interrupt Vector Register
const LAPIC_EOI: usize  = LAPIC_BASE + 0x0B0; // End of Interrupt Register
const LAPIC_LVT_TIMER: usize = LAPIC_BASE + 0x320; // LVT Timer Register
const LAPIC_TICR: usize = LAPIC_BASE + 0x380; // Timer Initial Count Register
const LAPIC_TDCR: usize = LAPIC_BASE + 0x3E0; // Timer Divide Configuration Register

pub const TIMER_VECTOR: u8 = 32; // IDT Vector 32 (0x20)
pub const MAX_THREADS: usize = 3;

/// 完整 64-bit 執行緒控制塊 (TCB) 上下文結構 (176 Bytes)
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ThreadContext {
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
    // 以下 5 個欄位與 CPU 硬體中斷自動壓入的 Stack Frame 100% 佈局對齊！
    pub rip: usize,
    pub cs: usize,
    pub rflags: usize,
    pub rsp: usize,
    pub ss: usize,
}

impl ThreadContext {
    pub const fn empty() -> Self {
        Self {
            r15: 0, r14: 0, r13: 0, r12: 0, r11: 0, r10: 0, r9: 0, r8: 0,
            rbp: 0, rdi: 0, rsi: 0, rdx: 0, rcx: 0, rbx: 0, rax: 0,
            rip: 0, cs: 0x23, rflags: 0x202, rsp: 0, ss: 0x1B,
        }
    }

    /// 初始化一個全新的 Ring 3 User Space 執行緒現場
    pub fn new_ring3(entry_addr: usize, stack_top: usize, arg0: usize) -> Self {
        let mut ctx = Self::empty();
        ctx.rip = entry_addr;
        ctx.cs = 0x23;     // User Code Segment (0x20 | RPL 3)
        ctx.rflags = 0x202; // IF = 1 (必須開啟硬體中斷，Timer 才能搶佔它！)
        ctx.rsp = stack_top;
        ctx.ss = 0x1B;     // User Data Segment (0x18 | RPL 3)
        ctx.rdi = arg0;    // System V AMD64 ABI 第一參數 RDI
        ctx
    }
}

#[no_mangle]
pub static mut TCB_LIST: [ThreadContext; MAX_THREADS] = [ThreadContext::empty(); MAX_THREADS];

#[no_mangle]
pub static mut CURRENT_TID: usize = 0;

/// 註冊 3 隻並發運行的 Ring 3 服務 (z-init, z-npud, z-agentd)
pub unsafe fn init_tcb_pool(
    entries: [usize; MAX_THREADS],
    stacks: [usize; MAX_THREADS],
    args: [usize; MAX_THREADS],
) {
    for i in 0..MAX_THREADS {
        TCB_LIST[i] = ThreadContext::new_ring3(entries[i], stacks[i], args[i]);
    }
    CURRENT_TID = 0;
}

/// 初始化 Local APIC 與週期性 Timer 中斷
pub unsafe fn init_lapic_timer() {
    // 1. 啟用 Local APIC (設定 SVR bit 8 = 1，Spurious Vector = 0xFF)
    let svr = read_volatile(LAPIC_SVR as *const u32);
    write_volatile(LAPIC_SVR as *mut u32, svr | 0x1FF);

    // 2. 設定分頻器為 Divide by 16 (0x3)
    write_volatile(LAPIC_TDCR as *mut u32, 0x3);

    // 3. 設定 LVT Timer 為 Periodic 週期模式 (bit 17 = 1) + 中斷向量 32
    write_volatile(LAPIC_LVT_TIMER as *mut u32, (1 << 17) | (TIMER_VECTOR as u32));

    // 4. 寫入初始計數值啟動倒數計時 (每次歸零即觸發 Vector 32 搶佔排程)
    write_volatile(LAPIC_TICR as *mut u32, 0x0040_0000);
}

#[inline(always)]
unsafe fn lapic_send_eoi() {
    write_volatile(LAPIC_EOI as *mut u32, 0);
}

extern "C" {
    pub fn apic_timer_irq_entry();
}

// ============================================================================
// 零動態配置上下文切換跳板：保存舊 TCB -> Round-Robin 切換 -> 載入新 TCB 並 iretq！
// ============================================================================
global_asm!(r#"
.section .text
.globl apic_timer_irq_entry
apic_timer_irq_entry:
    # 1. 此刻 CPU 已在 Ring 0 核心堆疊壓入 5 個硬體暫存器: [RIP, CS, RFLAGS, RSP, SS] (40 Bytes)
    #    接著壓入全部 15 個通用暫存器 (120 Bytes)，堆疊頂端剛好構成完整的 ThreadContext (160 Bytes)！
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

    # 2. 傳入當前核心堆疊指標 (RDI = RSP) 給 Rust 排程器執行 TCB 複製與 Round-Robin 切換
    mov rdi, rsp
    call rust_schedule_next

    # 3. Rust 排程器已將「下一個執行緒的 ThreadContext」覆寫至當前堆疊頂端！
    #    直接還原 15 個通用暫存器並執行 iretq 切換至新服務的 Ring 3 現場！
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
extern "C" fn rust_schedule_next(frame_ptr: *mut ThreadContext) {
    unsafe {
        // 1. 將剛剛被中斷的執行緒現場保存回 TCB_LIST[CURRENT_TID]
        TCB_LIST[CURRENT_TID] = *frame_ptr;

        // 2. Round-Robin 輪轉選出下一個就緒服務 (0: z-init -> 1: z-npud -> 2: z-agentd)
        CURRENT_TID = (CURRENT_TID + 1) % MAX_THREADS;

        // 3. 將新服務的 TCB 現場載入堆疊幀，準備由組語 iretq 恢復執行
        *frame_ptr = TCB_LIST[CURRENT_TID];

        // 4. 發送 Local APIC End-Of-Interrupt 確認訊號，允許下一次 Timer 中斷
        lapic_send_eoi();
    }
}
''',

    # 2. 完整 IDT 中斷描述符表 (註冊 Vector 32 APIC Timer 搶佔入口)
    "kernel/src/arch/x86_64/idt.rs": r'''use core::arch::asm;
use crate::arch::x86_64::sched::{apic_timer_irq_entry, TIMER_VECTOR};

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
            selector: 0x08,  // Kernel Code Segment
            ist: 0,
            type_attr: 0x8E, // Present(1) | DPL(0) | 64-bit Interrupt Gate (0xE, 進入時自動關中斷)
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

pub unsafe fn init_idt() {
    IDT[TIMER_VECTOR as usize] = IdtEntry::new_interrupt_gate(apic_timer_irq_entry as usize);
    let ptr = IdtPtr {
        limit: (core::mem::size_of::<[IdtEntry; 256]>() - 1) as u16,
        base: IDT.as_ptr() as u64,
    };
    asm!("lidt [{}]", in(reg) &ptr, options(readonly, nostack, preserves_flags));
}
''',

    # 3. 更新 x86_64 模組匯出 idt 與 sched
    "kernel/src/arch/x86_64/mod.rs": "pub mod idt;\npub mod sched;\npub mod syscall;\npub mod uart;\npub mod vga;\n",

    # 4. 更新 kernel/src/main.rs：同時在 Ring 3 並發啟動 z-init、z-npud 與 z-agentd 三隻服務！
    "kernel/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::{asm, global_asm};
use core::panic::PanicInfo;
use core::ptr::write_bytes;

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

/// 輔助函式：供 Ring 3 服務透過 syscall 向微核心發送 SCXML 狀態心跳
#[cfg(target_arch = "x86_64")]
#[inline(always)]
fn ring3_report_scxml_state(service_id: usize, state_id: usize, iter: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize,
            in("rdi") service_id,
            in("rsi") state_id,
            in("rdx") iter,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

#[cfg(target_arch = "x86_64")]
fn busy_delay(loops: usize) {
    for _ in 0..loops {
        unsafe { asm!("pause"); }
    }
}

/// [Ring 3 Process #1] z-init 系統總管
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn ring3_zinit_task(_arg: usize) -> ! {
    let mut step = 0usize;
    loop {
        ring3_report_scxml_state(1, step % 3, step);
        step += 1;
        busy_delay(2_000_000);
    }
}

/// [Ring 3 Process #2] z-npud NPU 推論服務
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn ring3_znpud_task(_arg: usize) -> ! {
    let mut frame = 0usize;
    loop {
        // 輪流在 Idle(0) -> Inferencing(1) -> Publishing(2) 之間切換
        ring3_report_scxml_state(2, frame % 3, frame);
        frame += 1;
        busy_delay(2_000_000);
    }
}

/// [Ring 3 Process #3] z-agentd AI 決策沙盒服務
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn ring3_zagentd_task(_arg: usize) -> ! {
    let mut decision = 0usize;
    loop {
        // 輪流在 Observing(0) -> Reasoning(1) -> Acting(2) 之間切換
        ring3_report_scxml_state(3, decision % 3, decision);
        decision += 1;
        busy_delay(2_000_000);
    }
}

#[cfg(target_arch = "x86_64")]
static mut USER_STACKS: [[u8; 16384]; 3] = [[0; 16384]; 3];
#[cfg(target_arch = "x86_64")]
static mut KERNEL_SYSCALL_STACK_BUF: [u8; 16384] = [0; 16384];

fn kernel_common_main(arch_name: &str, arg0: usize) -> ! {
    #[cfg(target_arch = "x86_64")]
    unsafe {
        arch::x86_64::uart::EarlyCom1::init();
