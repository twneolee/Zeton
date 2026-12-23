from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART7 = {
    # 1. 每行程獨立 4 級分頁管理與 CR3 隔離建構器 (kernel/src/arch/x86_64/vspace.rs)
    "kernel/src/arch/x86_64/vspace.rs": r'''use core::arch::asm;

const PAGE_SIZE: usize = 4096;

pub const PTE_P: u64  = 1 << 0; // Present
pub const PTE_W: u64  = 1 << 1; // Writable
pub const PTE_U: u64  = 1 << 2; // User Accessible (Ring 3 可存取)
pub const PTE_PS: u64 = 1 << 7; // Page Size (2MB Huge Page)

#[repr(C, align(4096))]
#[derive(Clone, Copy)]
pub struct PageTable4K {
    pub entries: [u64; 512],
}

impl PageTable4K {
    pub const fn empty() -> Self {
        Self { entries: [0; 512] }
    }
}

/// 靜態預分配頁表池（供 3 隻服務各自建立獨立 PML4/PDPT/PD/PT，零堆積動態配置）
static mut PT_POOL: [PageTable4K; 32] = [PageTable4K::empty(); 32];
static mut PT_NEXT_IDX: usize = 0;

unsafe fn alloc_zeroed_pt() -> &'static mut PageTable4K {
    let idx = PT_NEXT_IDX;
    assert!(idx < 32, "靜態頁表池已耗盡");
    PT_NEXT_IDX += 1;
    PT_POOL[idx] = PageTable4K::empty();
    &mut PT_POOL[idx]
}

/// 為單一服務建立專屬隔離頁表 (PML4)：
/// - 映射核心程式碼與數據區 (0..4MB, 設定 U=1 讓內嵌測試函式可於 Ring 3 執行)
/// - 映射 Local APIC MMIO (0xFEE00000, 僅 U=0 核心態可存取！Ring 3 禁止碰觸！)
/// - 映射該服務專屬的「私有使用者堆疊虛擬位址 0x0000_7000_0000」-> 各自獨立的實體頁框！
pub unsafe fn build_isolated_process_pml4(private_stack_pa: usize) -> usize {
    let pml4 = alloc_zeroed_pt();

    // 1. 映射低位 0..4MB (包含核心與內嵌服務程式碼)
    map_2m_huge(pml4, 0x0000_0000, 0x0000_0000, PTE_P | PTE_W | PTE_U);
    map_2m_huge(pml4, 0x0020_0000, 0x0020_0000, PTE_P | PTE_W | PTE_U);

    // 2. 映射 Local APIC MMIO 區域 (0xFEE0_0000)，刻意不加 PTE_U (U=0 Supervisor-Only)！
    map_2m_huge(pml4, 0xFEE0_0000, 0xFEE0_0000, PTE_P | PTE_W);

    // 3. 在所有服務相同的虛擬位址 `0x0000_7000_0000` 映射各自獨立的 4KB 私有堆疊實體頁框！
    //    (z-init, z-npud, z-agentd 看到的虛擬位址都是 0x7000_0000，但底層實體 RAM 完全隔離！)
    const SHARED_VIRTUAL_STACK_BASE: usize = 0x0000_7000_0000;
    map_4k_page(pml4, SHARED_VIRTUAL_STACK_BASE, private_stack_pa, PTE_P | PTE_W | PTE_U);

    pml4 as *const _ as usize
}

unsafe fn map_2m_huge(pml4: &mut PageTable4K, va: usize, pa: usize, flags: u64) {
    let pml4_idx = (va >> 39) & 0x1FF;
    let pdpt_idx = (va >> 30) & 0x1FF;
    let pd_idx   = (va >> 21) & 0x1FF;

    let pdpt = get_or_create_next_table(&mut pml4.entries[pml4_idx], flags);
    let pd   = get_or_create_next_table(&mut pdpt.entries[pdpt_idx], flags);
    pd.entries[pd_idx] = (pa as u64) | flags | PTE_PS;
}

unsafe fn map_4k_page(pml4: &mut PageTable4K, va: usize, pa: usize, flags: u64) {
    let pml4_idx = (va >> 39) & 0x1FF;
    let pdpt_idx = (va >> 30) & 0x1FF;
    let pd_idx   = (va >> 21) & 0x1FF;
    let pt_idx   = (va >> 12) & 0x1FF;

    let pdpt = get_or_create_next_table(&mut pml4.entries[pml4_idx], flags);
    let pd   = get_or_create_next_table(&mut pdpt.entries[pdpt_idx], flags);
    let pt   = get_or_create_next_table(&mut pd.entries[pd_idx], flags);
    pt.entries[pt_idx] = (pa as u64) | flags;
}

unsafe fn get_or_create_next_table(entry: &mut u64, flags: u64) -> &'static mut PageTable4K {
    if (*entry & PTE_P) == 0 {
        let next_pt = alloc_zeroed_pt();
        let next_pa = next_pt as *const _ as u64;
        // 中間目錄表開放 U 權限，最終權限由葉節點控制
        *entry = next_pa | PTE_P | PTE_W | (flags & PTE_U);
        next_pt
    } else {
        let pa = (*entry & 0x000F_FFFF_FFFF_F000) as usize;
        &mut *(pa as *mut PageTable4K)
    }
}

/// 寫入 CR3 暫存器切換當前虛擬位址空間（自動刷新 TLB）
#[inline(always)]
pub unsafe fn switch_cr3(new_pml4_pa: usize) {
    let current_cr3: usize;
    asm!("mov {}, cr3", out(reg) current_cr3, options(nomem, nostack));
    if current_cr3 != new_pml4_pa {
        asm!("mov cr3, {}", in(reg) new_pml4_pa, options(nostack));
    }
}
''',

    # 2. 更新 sched.rs：在 ThreadContext 加入 cr3 欄位，每次上下文切換時同步換載 CR3！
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

/// CPU 中斷堆疊幀 (160 Bytes)
#[repr(C)]
#[derive(Clone, Copy)]
pub struct InterruptFrame {
    pub r15: usize, pub r14: usize, pub r13: usize, pub r12: usize,
    pub r11: usize, pub r10: usize, pub r9: usize,  pub r8: usize,
    pub rbp: usize, pub rdi: usize, pub rsi: usize, pub rdx: usize,
    pub rcx: usize, pub rbx: usize, pub rax: usize,
    pub rip: usize, pub cs: usize,  pub rflags: usize, pub rsp: usize, pub ss: usize,
}

/// 完整 TCB 控制塊：包含暫存器現場 + 該行程專屬頁表基底 (cr3)
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ThreadControlBlock {
    pub frame: InterruptFrame,
    pub cr3: usize, // 該服務專屬的 PML4 實體位址！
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
        // 1. 保存舊行程暫存器現場
        TCB_LIST[CURRENT_TID].frame = *frame_ptr;

        // 2. Round-Robin 輪轉選出下一個隔離服務
        CURRENT_TID = (CURRENT_TID + 1) % MAX_THREADS;

        // 3. 換載下一個服務的暫存器現場與專屬 CR3 頁表！
        *frame_ptr = TCB_LIST[CURRENT_TID].frame;
        switch_cr3(TCB_LIST[CURRENT_TID].cr3);

        // 4. 發送 EOI 結束中斷
        lapic_send_eoi();
    }
}
''',

    "kernel/src/arch/x86_64/mod.rs": "pub mod idt;\npub mod sched;\npub mod syscall;\npub mod uart;\npub mod vga;\npub mod vspace;\n",

    # 3. 更新 kernel/src/main.rs：為 3 隻服務配置各自獨立實體頁框並掛載至相同的虛擬堆疊位址 0x7000_0000！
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
