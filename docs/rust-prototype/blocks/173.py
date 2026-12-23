from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART13 = {
    # 1. 更新 syscall.rs：實作 Per-CPU 結構體、IA32_KERNEL_GS_BASE MSR 與 swapgs 無鎖組語入口！
    "kernel/src/arch/x86_64/syscall.rs": r'''use core::arch::{asm, global_asm};
use crate::kprintln;

const IA32_EFER: u32           = 0xC000_0080;
const IA32_STAR: u32           = 0xC000_0081;
const IA32_LSTAR: u32          = 0xC000_0082;
const IA32_FMASK: u32          = 0xC000_0084;
const IA32_KERNEL_GS_BASE: u32 = 0xC000_0102;

pub const MAX_CPUS: usize = 16;

/// 每顆 CPU 核心獨佔的系統呼叫控制塊（透過 swapgs + gs:[offset] 無鎖存取）
#[repr(C, align(64))]
#[derive(Clone, Copy)]
pub struct PerCpuSyscallBlock {
    pub kernel_rsp: usize,       // Offset 0x00: 該核心專屬的 Ring 0 系統呼叫堆疊頂端
    pub user_rsp_scratch: usize, // Offset 0x08: 臨時保存當前執行緒 User RSP 的私有槽位
    pub cpu_id: usize,           // Offset 0x10: 硬體核心編號
    _pad: [usize; 5],            // 填充至 64 Bytes (1 Cache Line)，防止多核偽共享 (False Sharing)
}

impl PerCpuSyscallBlock {
    pub const fn empty() -> Self {
        Self { kernel_rsp: 0, user_rsp_scratch: 0, cpu_id: 0, _pad: [0; 5] }
    }
}

#[repr(C, align(4096))]
struct SyscallStack16K([u8; 16384]);

/// 為最多 16 顆核心預先配置完全隔離的 Per-CPU 控制塊與 16KB 系統呼叫堆疊
static mut PER_CPU_BLOCKS: [PerCpuSyscallBlock; MAX_CPUS] = [PerCpuSyscallBlock::empty(); MAX_CPUS];
static mut PER_CPU_STACKS: [SyscallStack16K; MAX_CPUS] = [SyscallStack16K([0; 16384]); MAX_CPUS];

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

/// 初始化指定 CPU 核心的 syscall MSR 與專屬 IA32_KERNEL_GS_BASE (每顆核心啟動時各呼叫一次)
pub unsafe fn init_syscall_for_cpu(cpu_id: usize) {
    assert!(cpu_id < MAX_CPUS, "CPU ID 超出支援上限");

    let stack_top = (&raw const PER_CPU_STACKS[cpu_id] as usize) + 16384;
    PER_CPU_BLOCKS[cpu_id] = PerCpuSyscallBlock {
        kernel_rsp: stack_top,
        user_rsp_scratch: 0,
        cpu_id,
        _pad: [0; 5],
    };

    // 1. 開啟 EFER.SCE 與配置 STAR / LSTAR / FMASK
    let efer = rdmsr(IA32_EFER);
    wrmsr(IA32_EFER, efer | 1);
    wrmsr(IA32_STAR, (0x0010u64 << 48) | (0x0008u64 << 32));
    wrmsr(IA32_LSTAR, syscall_entry as usize as u64);
    wrmsr(IA32_FMASK, 1 << 9); // 進入 syscall 時自動遮蔽中斷 (IF=0)

    // 2. 將該核心專屬的 PerCpuSyscallBlock 位址寫入 IA32_KERNEL_GS_BASE MSR！
    let block_addr = &raw const PER_CPU_BLOCKS[cpu_id] as u64;
    wrmsr(IA32_KERNEL_GS_BASE, block_addr);
}

extern "C" {
    fn syscall_entry();
}

// ============================================================================
// 多核無鎖系統呼叫組語入口：透過 swapgs 精準切換至當前 CPU 核心專屬堆疊！
// ============================================================================
global_asm!(r#"
.section .text
.globl syscall_entry
syscall_entry:
    # 1. 交換 User GS 與 IA32_KERNEL_GS_BASE，此刻 gs:[0] 即為本核心專屬 PerCpuSyscallBlock！
    swapgs

    # 2. 無鎖保存 User RSP 至本核心私有槽位 gs:[8]，並切換 RSP 至本核心專屬堆疊 gs:[0]
    mov gs:[8], rsp
    mov rsp, gs:[0]

    # 3. 將 User RSP、R11、RCX、核心編號 gs:[16] 與參數壓入本核心私有堆疊
    push gs:[8]         # User RSP
    push r11            # User RFLAGS
    push rcx            # User RIP
    push rdi            # Arg0 (Service ID)
    push rsi            # Arg1 (Tensor Seq)
    push rdx            # Arg2 (Packed Data)

    # 4. 傳遞參數給 Rust 分派器: rust_on_syscall(id=rax, svc=rdi, seq=rsi, data=rdx, cpu_id=gs:[16])
    mov r8, gs:[16]     # 第 5 參數 R8 = 當前處理該 syscall 的硬體 CPU Core ID！
    mov rcx, rdx
    mov rdx, rsi
    mov rsi, rdi
    mov rdi, rax
    call rust_on_syscall

    # 5. 還原暫存器現場
    pop rdx
    pop rsi
    pop rdi
    pop rcx
    pop r11
    pop rsp

    # 6. 歸還 User GS 並極速返回 Ring 3！
    swapgs
    sysretq
"#);

#[no_mangle]
extern "C" fn rust_on_syscall(
    id: usize,
    service_id: usize,
    tensor_seq: usize,
    packed_data: usize,
    cpu_id: usize,
) -> usize {
    match id {
        0 => {
            match service_id {
                1 => {
                    let b = (packed_data as u32).to_le_bytes();
                    let t = [b[0] as i8, b[1] as i8, b[2] as i8, b[3] as i8];
                    kprintln!(
                        "[Core #{} | ZeroCopy] z-init  (Sensor R/W) | Seq=#{:<3} | 寫入 INT8 張量={:?}",
                        cpu_id, tensor_seq, t
                    );
                }
                2 => {
                    let safe_score = (packed_data & 0xFF) as u8 as i8;
                    let risk_score = ((packed_data >> 8) & 0xFF) as u8 as i8;
                    kprintln!(
                        "[Core #{} | ZeroCopy] z-npud  (TinyML R/W)| Seq=#{:<3} | INT8 矩陣推論: Safe={:4}, Risk={:4}",
                        cpu_id, tensor_seq, safe_score, risk_score
                    );
                }
                3 => {
                    let safe_score = (packed_data & 0xFF) as u8 as i8;
                    let risk_score = ((packed_data >> 8) & 0xFF) as u8 as i8;
                    let action = if safe_score >= risk_score { "CRUISE (120 cm/s)" } else { "SAFE_HOLD (0 cm/s)" };
                    kprintln!(
                        "[Core #{} | ZeroCopy] z-agentd(Policy R/O)| Seq=#{:<3} | 唯讀決策 (Safe={}, Risk={}) -> {}",
                        cpu_id, tensor_seq, safe_score, risk_score, action
                    );
                }
                _ => {}
            }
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

    # 2. 更新 smp.rs：在每個 AP 核心進入 Ring 3 前先初始化該核心專屬的 syscall MSR 與 IA32_KERNEL_GS_BASE！
    "kernel/src/arch/x86_64/smp.rs": r'''use core::arch::{asm, global_asm};
use core::ptr::{copy_nonoverlapping, read_volatile, write_volatile};
use core::sync::atomic::{AtomicUsize, Ordering};
use crate::arch::x86_64::sched::TCB_LIST;
use crate::arch::x86_64::syscall::{enter_ring3_process, init_syscall_for_cpu};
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
    write_volatile(MAILBOX_STACK as *mut u64, (&raw const AP_STACKS as usize) as u64);
    write_volatile(MAILBOX_ENTRY as *mut u64, ap_rust_entry as usize as u64);

    write_volatile(LAPIC_ICR_HI as *mut u32, 0);
    write_volatile(LAPIC_ICR_LOW as *mut u32, 0x000C_4500);
    delay_cycles(5_000_000);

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
    unsafe {
        // 為本 AP 核心獨立配置 IA32_KERNEL_GS_BASE 與 16KB 專屬 syscall 堆疊！
        init_syscall_for_cpu(cpu_id);
    }

    ONLINE_CPUS.fetch_add(1, Ordering::AcqRel);
    kprintln!("[SMP  ] AP Core #{} 已上線並完成 swapgs Per-CPU 系統呼叫堆疊隔離！", cpu_id);

    if cpu_id == 1 {
        unsafe {
            let npu_tcb = TCB_LIST[1];
            kprintln!("[Affinity] Core #1 專屬綁定 'z-npud' (CR3={:#x})，進入 Ring 3 專職 AI 推論！", npu_tcb.cr3);
            switch_cr3(npu_tcb.cr3);
            enter_ring3_process(npu_tcb.init_entry, npu_tcb.init_stack, 0);
        }
    }

    loop {
        unsafe { asm!("hlt"); }
    }
}
''',

    # 3. 更新 kernel/src/main.rs：BSP (Core 0) 呼叫 init_syscall_for_cpu(0)
    "kernel/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::{asm, global_asm};
use core::panic::PanicInfo;
use core::ptr::{write_bytes, write_volatile};
use core::sync::atomic::{AtomicU64, AtomicU32, Ordering};
use zeron_tiny_infer::TinyEdgeModel;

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
