from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART8 = {
    # 1. 更新 vspace.rs：支援在獨立 PML4 中掛載共享張量頁框 (0x6000_0000) 並控制唯讀/可寫權限！
    "kernel/src/arch/x86_64/vspace.rs": r'''use core::arch::asm;

pub const PTE_P: u64  = 1 << 0; // Present
pub const PTE_W: u64  = 1 << 1; // Writable
pub const PTE_U: u64  = 1 << 2; // User Accessible
pub const PTE_PS: u64 = 1 << 7; // 2MB Huge Page

/// 全系統統一的零拷貝張量池虛擬基底位址 (映射於所有服務的低半部空間)
pub const SHARED_TENSOR_POOL_VA: usize = 0x0000_6000_0000;
/// 各服務完全隔離的私有堆疊虛擬基底位址
pub const PRIVATE_STACK_VA: usize      = 0x0000_7000_0000;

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

/// 靜態頁表池 (擴充至 64 張，足夠容納 3 隻服務的私有堆疊與共享張量頁表樹)
static mut PT_POOL: [PageTable4K; 64] = [PageTable4K::empty(); 64];
static mut PT_NEXT_IDX: usize = 0;

unsafe fn alloc_zeroed_pt() -> &'static mut PageTable4K {
    let idx = PT_NEXT_IDX;
    assert!(idx < 64, "靜態頁表池已耗盡");
    PT_NEXT_IDX += 1;
    PT_POOL[idx] = PageTable4K::empty();
    &mut PT_POOL[idx]
}

/// 為單一服務建立完整隔離頁表：
/// 1. 0..4MB 程式碼區 (U=1)
/// 2. 0xFEE0_0000 Local APIC MMIO (U=0 核心獨佔)
/// 3. 0x7000_0000 -> `private_stack_pa` (每行程完全獨立的私有堆疊)
/// 4. 0x6000_0000 -> `shared_tensor_pa` (跨 CR3 零拷貝共享張量頁，支援獨立 R/W 權限控制！)
pub unsafe fn build_process_vspace_with_shm(
    private_stack_pa: usize,
    shared_tensor_pa: usize,
    shm_writable: bool,
) -> usize {
    let pml4 = alloc_zeroed_pt();

    // 1. 映射低位 0..4MB
    map_2m_huge(pml4, 0x0000_0000, 0x0000_0000, PTE_P | PTE_W | PTE_U);
    map_2m_huge(pml4, 0x0020_0000, 0x0020_0000, PTE_P | PTE_W | PTE_U);

    // 2. 映射 Local APIC MMIO (僅 U=0 核心態可存取)
    map_2m_huge(pml4, 0xFEE0_0000, 0xFEE0_0000, PTE_P | PTE_W);

    // 3. 映射該服務專屬的 4KB 私有堆疊頁框
    map_4k_page(pml4, PRIVATE_STACK_VA, private_stack_pa, PTE_P | PTE_W | PTE_U);

    // 4. 映射跨 CR3 零拷貝 z-tensor-pool 共享記憶體頁框 (依服務角色決定是否給予 PTE_W 寫入權)
    let mut shm_flags = PTE_P | PTE_U;
    if shm_writable {
        shm_flags |= PTE_W;
    }
    map_4k_page(pml4, SHARED_TENSOR_POOL_VA, shared_tensor_pa, shm_flags);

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
        *entry = next_pa | PTE_P | PTE_W | (flags & PTE_U);
        next_pt
    } else {
        let pa = (*entry & 0x000F_FFFF_FFFF_F000) as usize;
        &mut *(pa as *mut PageTable4K)
    }
}

#[inline(always)]
pub unsafe fn switch_cr3(new_pml4_pa: usize) {
    let current_cr3: usize;
    asm!("mov {}, cr3", out(reg) current_cr3, options(nomem, nostack));
    if current_cr3 != new_pml4_pa {
        asm!("mov cr3, {}", in(reg) new_pml4_pa, options(nostack));
    }
}
''',

    # 2. 更新 syscall.rs：讓 syscall 同時印出跨 CR3 傳遞的張量數值，驗證零拷貝記憶體同步！
    "kernel/src/arch/x86_64/syscall.rs": r'''use core::arch::{asm, global_asm};
use crate::kprintln;

const IA32_EFER: u32 = 0xC000_0080;
const IA32_STAR: u32 = 0xC000_0081;
const IA32_LSTAR: u32 = 0xC000_0082;
const IA32_FMASK: u32 = 0xC000_0084;

#[inline]
unsafe fn rdmsr(msr: u32) -> u64 {
    let (lo, hi): (u32, u32);
    asm!("rdmsr", in("ecx") msr, out("eax") lo, out("edx") hi, options(nomem, nostack));
    ((hi as u64) << 32) | (lo as u64)
}

#[inline]
unsafe fn wrmsr(msr: u32, val: u64) {
    asm!("wrmsr", in("ecx") msr, in("eax") val as u32, in("edx") (val >> 32) as u32, options(nomem, nostack));
}

#[no_mangle]
static mut KERNEL_SYSCALL_RSP: usize = 0;
#[no_mangle]
static mut USER_SAVED_RSP: usize = 0;

pub unsafe fn init_syscall(kernel_rsp: usize) {
    KERNEL_SYSCALL_RSP = kernel_rsp;
    let efer = rdmsr(IA32_EFER);
    wrmsr(IA32_EFER, efer | 1);
    wrmsr(IA32_STAR, (0x0010u64 << 48) | (0x0008u64 << 32));
    wrmsr(IA32_LSTAR, syscall_entry as usize as u64);
    wrmsr(IA32_FMASK, 1 << 9);
}

extern "C" {
    fn syscall_entry();
}

global_asm!(r#"
.section .text
.globl syscall_entry
syscall_entry:
    mov [rip + USER_SAVED_RSP], rsp
    mov rsp, [rip + KERNEL_SYSCALL_RSP]

    push [rip + USER_SAVED_RSP]
    push r11
    push rcx
    push rdi
    push rsi
    push rdx

    mov rcx, rdx
    mov rdx, rsi
    mov rsi, rdi
    mov rdi, rax
    call rust_on_syscall

    pop rdx
    pop rsi
    pop rdi
    pop rcx
    pop r11
    pop rsp
    sysretq
"#);

#[no_mangle]
extern "C" fn rust_on_syscall(id: usize, service_id: usize, tensor_seq: usize, tensor_val: usize) -> usize {
    match id {
        0 => {
            let svc_name = match service_id {
                1 => "z-init  (Producer R/W)",
                2 => "z-npud  (Infer    R/W)",
                3 => "z-agentd(Consumer R/O)",
                _ => "Unknown",
            };
            kprintln!(
                "[ZeroCopy IPC] {} | 共享張量 Seq=#{:<3} | 讀取/計算值={:#x}",
                svc_name, tensor_seq, tensor_val
            );
            0
        }
        _ => usize::MAX,
    }
}

pub unsafe fn enter_ring3_process(entry_addr: usize, user_stack_top: usize, boot_arg: usize) -> ! {
    asm!(
        "cli",
        "mov ax, 0x1B",
        "mov ds, ax",
        "mov es, ax",
        "mov fs, ax",
        "mov gs, ax",
        "push 0x1B",
        "push {stack}",
        "push 0x202",
        "push 0x23",
        "push {entry}",
        "mov rdi, {arg}",
        "iretq",
        stack = in(reg) user_stack_top,
        entry = in(reg) entry_addr,
        arg = in(reg) boot_arg,
        options(noreturn)
    );
}
''',

    # 3. 更新 kernel/src/main.rs：3 隻隔離服務透過 0x6000_0000 共享記憶體進行原子零拷貝張量接力！
    "kernel/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::{asm, global_asm};
use core::panic::PanicInfo;
use core::ptr::write_bytes;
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

/// 位於跨 CR3 共享記憶體 0x6000_0000 的原子張量控制塊
#[repr(C)]
pub struct SharedTensorCell {
    pub seq: AtomicU64,
    pub sensor_payload: AtomicU32,
    pub npu_result: AtomicU32,
}

#[cfg(target_arch = "x86_64")]
#[inline(always)]
fn ring3_report(service_id: usize, seq: usize, val: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize,
            in("rdi") service_id,
            in("rsi") seq,
            in("rdx") val,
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

/// [CR3 #0: z-init / 感測生產者] 寫入感測張量至 0x6000_0000 並原子發布
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn ring3_zinit_task(_arg: usize) -> ! {
    let shm = unsafe { &*(arch::x86_64::vspace::SHARED_TENSOR_POOL_VA as *const SharedTensorCell) };
    let mut counter = 1u64;
    loop {
        let raw_sensor = (0x1000 + counter as u32) & 0xFFFF;
        shm.sensor_payload.store(raw_sensor, Ordering::Relaxed);
        shm.seq.store(counter, Ordering::Release);
        ring3_report(1, counter as usize, raw_sensor as usize);
        counter += 1;
        busy_delay(2_500_000);
    }
}

/// [CR3 #1: z-npud / 推論服務] 零拷貝讀取 0x6000_0000 感測張量，原地寫入推理分數
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn ring3_znpud_task(_arg: usize) -> ! {
    let shm = unsafe { &*(arch::x86_64::vspace::SHARED_TENSOR_POOL_VA as *const SharedTensorCell) };
    let mut last_seen = 0u64;
    loop {
        let cur_seq = shm.seq.load(Ordering::Acquire);
        if cur_seq != last_seen {
            let sensor = shm.sensor_payload.load(Ordering::Relaxed);
            // 模擬 NPU 量化推論特徵變換 (sensor * 2 + 0x42)
            let inferred = (sensor.wrapping_mul(2)) ^ 0x42;
            shm.npu_result.store(inferred, Ordering::Release);
            ring3_report(2, cur_seq as usize, inferred as usize);
