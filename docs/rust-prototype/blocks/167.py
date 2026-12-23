from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART10 = {
    # 1. 在 kernel/Cargo.toml 掛載 zeron-tiny-infer 共用庫（純 no_std 零依賴，供內嵌 Ring 3 任務呼叫）
    "kernel/Cargo.toml": r'''[package]
name = "zeron-kernel"
version = "0.1.0"
edition = "2021"

[dependencies]
zeron-tiny-infer = { path = "../libs/zeron-tiny-infer" }
''',

    # 2. 更新 syscall.rs：格式化印出 4 維感測輸入、INT8 神經網路推理輸出 (Safe vs Risk) 與決策結果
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
extern "C" fn rust_on_syscall(id: usize, service_id: usize, tensor_seq: usize, packed_data: usize) -> usize {
    match id {
        0 => {
            match service_id {
                1 => {
                    let b = (packed_data as u32).to_le_bytes();
                    let t = [b[0] as i8, b[1] as i8, b[2] as i8, b[3] as i8];
                    kprintln!(
                        "[ZeroCopy IPC] z-init  (Sensor R/W) | Seq=#{:<3} | 寫入 INT8 張量={:?}",
                        tensor_seq, t
                    );
                }
                2 => {
                    let safe_score = (packed_data & 0xFF) as u8 as i8;
                    let risk_score = ((packed_data >> 8) & 0xFF) as u8 as i8;
                    kprintln!(
                        "[ZeroCopy IPC] z-npud  (TinyML R/W)| Seq=#{:<3} | INT8 矩陣推論結果: Safe={:4}, Risk={:4}",
                        tensor_seq, safe_score, risk_score
                    );
                }
                3 => {
                    let safe_score = (packed_data & 0xFF) as u8 as i8;
                    let risk_score = ((packed_data >> 8) & 0xFF) as u8 as i8;
                    let action = if safe_score >= risk_score { "CRUISE (120 cm/s)" } else { "SAFE_HOLD (0 cm/s)" };
                    kprintln!(
                        "[ZeroCopy IPC] z-agentd(Policy R/O)| Seq=#{:<3} | 唯讀驗證 (Safe={}, Risk={}) -> 決策: {}",
                        tensor_seq, safe_score, risk_score, action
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

    # 3. 更新 kernel/src/main.rs：將 TinyEdgeModel 量化神經網路接入 ring3_znpud_task！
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
    pub sensor_tensor_i8x4: AtomicU32, // 4 維 INT8 感測器輸入張量 [f0, f1, f2, f3]
    pub npu_logits_i8x2: AtomicU32,    // 2 維 INT8 神經網路輸出 [safe_score, risk_score]
}

/// 內建於唯讀記憶體的 INT8 量化雙層感知神經網路權重 (In=4 -> Hidden=4 -> Out=2)
static NPU_W1_INT8: [i8; 16] = [
     64,  32, -16,   8,
    -32,  64,  16,  -8,
     16,  16,  64,  32,
    -64, -32,  16,  64,
];
static NPU_W2_INT8: [i8; 8] = [
     48, -32,  64, -16, // 輸出維度 0: 安全通行信心分數 (Safe Score)
    -48,  64, -32,  64, // 輸出維度 1: 障礙物碰撞風險分數 (Risk Score)
];
static TINY_NPU_MODEL: TinyEdgeModel = TinyEdgeModel {
    w1: &NPU_W1_INT8,
    w2: &NPU_W2_INT8,
    scale1_q16: 1024, // Q16.16 定點縮放因子 (1/64)
    scale2_q16: 1024,
};

#[cfg(target_arch = "x86_64")]
#[inline(always)]
fn ring3_report(service_id: usize, seq: usize, packed: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize,
            in("rdi") service_id,
            in("rsi") seq,
            in("rdx") packed,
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

/// [CR3 #0: z-init / 感測生產者] 產生 4 維 INT8 感測張量寫入 0x6000_0000
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn ring3_zinit_task(_arg: usize) -> ! {
    let shm = unsafe { &*(arch::x86_64::vspace::SHARED_TENSOR_POOL_VA as *const SharedTensorCell) };
    let mut counter = 1u64;
    loop {
        // 第 3 幀刻意模擬突發障礙物感測特徵 (負向視覺距離 + 高雷達反射)，其餘幀為安全巡航特徵
        let tensor: [i8; 4] = if counter == 3 {
            [-40, 80, -30, 90]
        } else {
            [40, -10, 50, -20]
        };
        let packed_in = u32::from_le_bytes([
            tensor[0] as u8,
            tensor[1] as u8,
            tensor[2] as u8,
            tensor[3] as u8,
        ]);

        shm.sensor_tensor_i8x4.store(packed_in, Ordering::Relaxed);
        shm.seq.store(counter, Ordering::Release);
        ring3_report(1, counter as usize, packed_in as usize);

        counter += 1;
        busy_delay(2_500_000);
    }
}

/// [CR3 #1: z-npud / NPU 推論服務] 在 Ring 3 執行真實 INT8 量化矩陣乘法與 ReLU 前向推論！
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn ring3_znpud_task(_arg: usize) -> ! {
    let shm = unsafe { &*(arch::x86_64::vspace::SHARED_TENSOR_POOL_VA as *const SharedTensorCell) };
    let mut last_seen = 0u64;
    loop {
        let cur_seq = shm.seq.load(Ordering::Acquire);
        if cur_seq != last_seen {
            // 1. 零拷貝讀取 4 維 INT8 感測輸入張量
            let raw_bytes = shm.sensor_tensor_i8x4.load(Ordering::Relaxed).to_le_bytes();
            let input_i8 = [
                raw_bytes[0] as i8,
                raw_bytes[1] as i8,
                raw_bytes[2] as i8,
                raw_bytes[3] as i8,
            ];

            // 2. 在 Ring 3 堆疊上執行真實 INT8 量化神經網路推論 (MatMul + ReLU + MatMul)
            let mut hidden_scratch = [0i8; 4];
            let mut logits_out = [0i8; 2];
            TINY_NPU_MODEL.forward(&input_i8, &mut hidden_scratch, &mut logits_out);

            // 3. 打包推理結果 [safe_score, risk_score] 寫回跨 CR3 共享記憶體
            let packed_out = u32::from_le_bytes([logits_out[0] as u8, logits_out[1] as u8, 0, 0]);
            shm.npu_logits_i8x2.store(packed_out, Ordering::Release);
            ring3_report(2, cur_seq as usize, packed_out as usize);

            last_seen = cur_seq;
        }
        busy_delay(1_000_000);
    }
}

/// [CR3 #2: z-agentd / AI 決策消費者] 唯讀讀取神經網路推理分數，並在 Seq=3 測試 #PF 故障自癒
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn ring3_zagentd_task(restart_gen: usize) -> ! {
    let shm_va = arch::x86_64::vspace::SHARED_TENSOR_POOL_VA;
    let shm = unsafe { &*(shm_va as *const SharedTensorCell) };
    let mut last_decided = 0u64;

    loop {
        let cur_seq = shm.seq.load(Ordering::Acquire);
        if cur_seq != last_decided {
            if restart_gen == 0 && cur_seq == 3 {
                unsafe {
                    write_volatile(shm_va as *mut u32, 0xDEAD_BEEF); // 觸發 #PF 硬體隔離測試
                }
            }
            let logits = shm.npu_logits_i8x2.load(Ordering::Acquire);
            ring3_report(3, cur_seq as usize, logits as usize);
            last_decided = cur_seq;
        }
        busy_delay(1_000_000);
    }
}
