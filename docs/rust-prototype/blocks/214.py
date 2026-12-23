from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART25 = {
    # 1. 更新 kernel/src/hal/mod.rs：跨平台 ArchVSpace 與 ArchConsole 統一介面
    "kernel/src/hal/mod.rs": r'''#![no_std]

pub trait ArchVSpace {
    unsafe fn create_process_vspace(
        stack_pa: usize,
        shm_pa: usize,
        telem_pa: usize,
        shm_writable: bool,
    ) -> usize;

    unsafe fn map_user_page(root_pa: usize, va: usize, pa: usize, writable: bool);
    unsafe fn switch_vspace(root_pa: usize);
}

pub trait ArchConsole {
    fn putchar(ch: u8);
    fn try_getchar() -> Option<u8>;
}

pub struct CurrentArch;
''',

    # 2. 跨平台統一系統呼叫與熱更新分派器 (kernel/src/syscall_dispatch.rs)
    "kernel/src/syscall_dispatch.rs": r'''#![no_std]

use core::ptr::write_volatile;
use core::sync::atomic::Ordering;
use crate::hal::{ArchConsole, CurrentArch};
use crate::sched::{respawn_service_tcb, ThreadState, CURRENT_TID, MAX_THREADS, UNIFIED_TCB_POOL};
use crate::{kprintln, TELEMETRY_PAGE, ZAGENT_STATE_NAMES, ZINIT_STATE_NAMES, ZNPUD_STATE_NAMES};

pub unsafe fn push_key_to_ring(mut ch: u8) {
    if ch == b'\r' { ch = b'\n'; }
    if ch == 0x7F { ch = 0x08; }
    let head = TELEMETRY_PAGE.kbd_head.load(Ordering::Relaxed) as usize;
    let next = (head + 1) % 64;
    if next != (TELEMETRY_PAGE.kbd_tail.load(Ordering::Acquire) as usize) {
        let buf_ptr = &raw const TELEMETRY_PAGE.kbd_ring as *mut u8;
        write_volatile(buf_ptr.add(head), ch);
        TELEMETRY_PAGE.kbd_head.store(next as u32, Ordering::Release);
    }
}

pub fn unified_syscall_handler(id: usize, a0: usize, a1: usize, a2: usize, cpu_id: usize) -> usize {
    match id {
        0 => {
            if unsafe { TELEMETRY_PAGE.quiet_logs.load(Ordering::Acquire) } == 0 {
                match a0 {
                    1 | 4 => {
                        let tag = if a0 == 1 { "z-init#A" } else { "z-init#B (接管主權)" };
                        let b = (a2 as u32).to_le_bytes();
                        kprintln!(
                            "[Core #{} | ZeroCopy] {:<18} | Seq=#{:<3} | INT8 張量={:?}",
                            cpu_id, tag, a1, [b[0] as i8, b[1] as i8, b[2] as i8, b[3] as i8]
                        );
                    }
                    2 => {
                        kprintln!(
                            "[Core #{} | ZeroCopy] z-npud  (TinyML R/W)| Seq=#{:<3} | 推論: Safe={:4}, Risk={:4}",
                            cpu_id, a1, (a2 & 0xFF) as u8 as i8, ((a2 >> 8) & 0xFF) as u8 as i8
                        );
                    }
                    3 => {
                        let (s, r) = ((a2 & 0xFF) as u8 as i8, ((a2 >> 8) & 0xFF) as u8 as i8);
                        kprintln!(
                            "[Core #{} | ZeroCopy] z-agentd(Policy R/O)| Seq=#{:<3} | 決策 (Safe={}, Risk={}) -> {}",
                            cpu_id, a1, s, r, if s >= r { "CRUISE" } else { "SAFE_HOLD" }
                        );
                    }
                    _ => {}
                }
            }
            0
        }
        1 => {
            let caller = unsafe { CURRENT_TID };
            if caller == 0 || caller == 3 {
                kprintln!("[監督決策] 核准重啟 TID={}！完成主備無縫切換！", a0);
                unsafe {
                    respawn_service_tcb(a0, a1);
                    #[cfg(target_arch = "x86_64")]
                    crate::arch::x86_64::sched::supervisor_respawn_tcb(a0, a1);
                    #[cfg(target_arch = "aarch64")]
                    crate::arch::aarch64::exception::reset_saved_frame(a0);
                    #[cfg(target_arch = "riscv64")]
                    crate::arch::riscv64::trap::reset_saved_frame(a0);
                }
                0
            } else {
                usize::MAX
            }
        }
        2 => {
            let caller = unsafe { CURRENT_TID };
            if caller == 0 || caller == 3 || caller == 4 {
                kprintln!("\n[舊核心 v0.1.0 交接] 正在執行跨架構靜默交棒至 v0.2.0-LiveUpdated...");
                unsafe {
                    TELEMETRY_PAGE.kernel_live_updated.store(1, Ordering::Release);
                    #[cfg(target_arch = "x86_64")]
                    {
                        let mut vga = crate::arch::x86_64::vga::VgaText::new(0x0B);
                        vga.clear();
                        vga.write_str("ZeroN OS v0.2.0-LiveUpdated — Hot-Swap Complete!\n");
                    }
                }
                kprintln!("[新核心 v0.2.0 接管] 熱升級完成！保留 {} 隻運行中進程！\n", MAX_THREADS);
                0
            } else {
                usize::MAX
            }
        }
        3 => {
            if let Some(rx) = CurrentArch::try_getchar() {
                unsafe { push_key_to_ring(rx); }
            }
            if a0 != 0 {
                CurrentArch::putchar(a0 as u8);
            }
            0
        }
        4 => {
            let ver = if unsafe { TELEMETRY_PAGE.kernel_live_updated.load(Ordering::Acquire) } == 1 {
                "v0.2.0-LiveUpdated"
            } else {
                "v0.1.0"
            };
            kprintln!("\n=== ZeroN OS 跨平台系統進程表 (Kernel: {}) ===", ver);
            kprintln!("TID | 服務名稱   | 綁定核心 | 運行狀態 | 當前 SCXML State   | 重啟次數");
            kprintln!("----+------------+----------+----------+--------------------+---------");
            for tid in 0..MAX_THREADS {
                let tcb = unsafe { UNIFIED_TCB_POOL[tid] };
                let st_id = unsafe { TELEMETRY_PAGE.last_states[tid].load(Ordering::Acquire) as usize };
                let (name, tbl) = match tid {
                    0 => ("z-init#A", ZINIT_STATE_NAMES),
                    1 => ("z-npud", ZNPUD_STATE_NAMES),
                    2 => ("z-agentd", ZAGENT_STATE_NAMES),
                    3 => ("z-init#B", ZINIT_STATE_NAMES),
                    4 => ("z-shell", &["InteractiveLoop"] as &[&str]),
                    _ => ("Unknown", &[] as &[&str]),
                };
                let st_name = tbl.get(st_id).copied().unwrap_or("Active");
                let run_st = if tcb.state == ThreadState::Ready { "Ready" } else { "Faulted" };
                kprintln!(
                    " {:<2} | {:<10} | Core #{:<2} | {:<8} | {:<18} | {}",
                    tid, name, tcb.pinned_cpu, run_st, st_name, tcb.restart_count
                );
            }
            kprintln!("================================================================\n");
            0
        }
        _ => usize::MAX,
    }
}
''',

    # 3. 更新 kernel/src/sched/mod.rs：統一 MAX_THREADS = 5 (含 z-shell)
    "kernel/src/sched/mod.rs": r'''#![no_std]

pub const MAX_THREADS: usize = 5;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum ThreadState {
    Ready,
    Faulted,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct UnifiedTcb {
    pub pc: usize,
    pub sp: usize,
    pub arg0: usize,
    pub status_reg: usize,
    pub vspace_root: usize,
    pub init_entry: usize,
    pub init_stack: usize,
    pub restart_count: usize,
    pub pinned_cpu: usize,
    pub state: ThreadState,
}

impl UnifiedTcb {
    pub const fn empty() -> Self {
        Self {
            pc: 0, sp: 0, arg0: 0, status_reg: 0, vspace_root: 0,
            init_entry: 0, init_stack: 0, restart_count: 0, pinned_cpu: 0,
            state: ThreadState::Ready,
        }
    }

    pub fn new_user(entry: usize, stack_top: usize, arg0: usize, root_pa: usize, cpu: usize) -> Self {
        #[cfg(target_arch = "x86_64")]
        let default_status = 0x202;
        #[cfg(target_arch = "aarch64")]
        let default_status = 0x0;
        #[cfg(target_arch = "riscv64")]
        let default_status = 1 << 5;

        Self {
            pc: entry, sp: stack_top, arg0, status_reg: default_status,
            vspace_root: root_pa, init_entry: entry, init_stack: stack_top,
            restart_count: 0, pinned_cpu: cpu, state: ThreadState::Ready,
        }
    }
}

#[no_mangle]
pub static mut UNIFIED_TCB_POOL: [UnifiedTcb; MAX_THREADS] = [UnifiedTcb::empty(); MAX_THREADS];

#[no_mangle]
pub static mut CURRENT_TID: usize = 0;

pub unsafe fn init_unified_scheduler(
    entries: [usize; MAX_THREADS],
    stacks: [usize; MAX_THREADS],
    args: [usize; MAX_THREADS],
    roots: [usize; MAX_THREADS],
    cpus: [usize; MAX_THREADS],
) {
    for i in 0..MAX_THREADS {
        UNIFIED_TCB_POOL[i] = UnifiedTcb::new_user(entries[i], stacks[i], args[i], roots[i], cpus[i]);
    }
    CURRENT_TID = 0;
}

pub unsafe fn select_next_ready_tid(cpu_id: usize) -> usize {
    let cur = CURRENT_TID;
    for step in 1..=MAX_THREADS {
        let cand = (cur + step) % MAX_THREADS;
        if UNIFIED_TCB_POOL[cand].pinned_cpu == cpu_id && UNIFIED_TCB_POOL[cand].state == ThreadState::Ready {
            CURRENT_TID = cand;
            return cand;
        }
    }
    4
}

pub unsafe fn freeze_current_and_switch(cpu_id: usize) -> (usize, UnifiedTcb) {
    let fault_tid = CURRENT_TID;
    UNIFIED_TCB_POOL[fault_tid].state = ThreadState::Faulted;
    let next_tid = select_next_ready_tid(cpu_id);
    (fault_tid, UNIFIED_TCB_POOL[next_tid])
}

pub unsafe fn respawn_service_tcb(target_tid: usize, new_arg0: usize) {
    if target_tid < MAX_THREADS {
        let old = UNIFIED_TCB_POOL[target_tid];
        let mut fresh = UnifiedTcb::new_user(
            old.init_entry, old.init_stack, new_arg0, old.vspace_root, old.pinned_cpu,
        );
        fresh.restart_count = old.restart_count + 1;
        UNIFIED_TCB_POOL[target_tid] = fresh;
    }
}
''',

    # 4. 三大架構的 ArchConsole 實作 (x86_64 COM1 / ARM64 PL011 / RISC-V NS16550)
    "kernel/src/arch/x86_64/uart.rs": r'''use core::arch::asm;
use core::fmt::{self, Write};
use crate::hal::{ArchConsole, CurrentArch};

const COM1: u16 = 0x3F8;
unsafe fn outb(p: u16, v: u8) { asm!("out dx, al", in("dx") p, in("al") v, options(nomem, nostack)); }
unsafe fn inb(p: u16) -> u8 { let r: u8; asm!("in al, dx", out("al") r, in("dx") p, options(nomem, nostack)); r }
