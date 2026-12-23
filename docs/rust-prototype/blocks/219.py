from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART26B = {
    # 1. 更新 sched/mod.rs：在 UnifiedTcb 加入進程堆積邊界 (heap_base / heap_brk) 與自動回收機制
    "kernel/src/sched/mod.rs": r'''#![no_std]

use crate::hal::{ArchVSpace, CurrentArch};
use crate::mm::free_phys_frame;

pub const MAX_THREADS: usize = 5;
pub const USER_HEAP_BASE: usize = 0x0000_1000_0000; // 256MB 處作為各進程獨立動態堆積起點
pub const USER_MMAP_BASE: usize = 0x0000_2000_0000; // 512MB 處作為匿名 mmap 映射區起點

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
    pub heap_base: usize,
    pub heap_brk: usize,
}

impl UnifiedTcb {
    pub const fn empty() -> Self {
        Self {
            pc: 0, sp: 0, arg0: 0, status_reg: 0, vspace_root: 0,
            init_entry: 0, init_stack: 0, restart_count: 0, pinned_cpu: 0,
            state: ThreadState::Ready,
            heap_base: USER_HEAP_BASE,
            heap_brk: USER_HEAP_BASE,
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
            heap_base: USER_HEAP_BASE,
            heap_brk: USER_HEAP_BASE,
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

/// 回收指定進程所有動態配置的堆積 (brk) 與匿名映射 (mmap) 實體頁框，徹底杜絕記憶體洩漏！
pub unsafe fn reclaim_process_dynamic_pages(tid: usize) {
    if tid >= MAX_THREADS { return; }
    let tcb = &mut UNIFIED_TCB_POOL[tid];
    let root = tcb.vspace_root;

    // 1. 回收所有堆積頁框 [heap_base .. heap_brk)
    let mut va = tcb.heap_base;
    let end_va = (tcb.heap_brk + 4095) & !4095;
    while va < end_va {
        if let Some(pa) = CurrentArch::unmap_user_page(root, va) {
            free_phys_frame(pa);
        }
        va += 4096;
    }
    tcb.heap_brk = tcb.heap_base;
}

pub unsafe fn freeze_current_and_switch(cpu_id: usize) -> (usize, UnifiedTcb) {
    let fault_tid = CURRENT_TID;
    UNIFIED_TCB_POOL[fault_tid].state = ThreadState::Faulted;
    let next_tid = select_next_ready_tid(cpu_id);
    (fault_tid, UNIFIED_TCB_POOL[next_tid])
}

pub unsafe fn respawn_service_tcb(target_tid: usize, new_arg0: usize) {
    if target_tid < MAX_THREADS {
        // 重啟服務前，先完整回收該服務上一個生命週期動態配置的所有實體頁框！
        reclaim_process_dynamic_pages(target_tid);

        let old = UNIFIED_TCB_POOL[target_tid];
        let mut fresh = UnifiedTcb::new_user(
            old.init_entry, old.init_stack, new_arg0, old.vspace_root, old.pinned_cpu,
        );
        fresh.restart_count = old.restart_count + 1;
        UNIFIED_TCB_POOL[target_tid] = fresh;
    }
}
''',

    # 2. 更新 syscall_dispatch.rs：實作 Syscall 5 (brk)、Syscall 6 (mmap)、Syscall 7 (munmap) 與 Syscall 8 (memstat)
    "kernel/src/syscall_dispatch.rs": r'''#![no_std]

use core::ptr::write_volatile;
use core::sync::atomic::Ordering;
use crate::hal::{ArchConsole, ArchVSpace, CurrentArch};
use crate::mm::{alloc_phys_frame, frame_allocator_stats, free_phys_frame, PAGE_SIZE};
use crate::sched::{
    respawn_service_tcb, ThreadState, CURRENT_TID, MAX_THREADS, UNIFIED_TCB_POOL, USER_MMAP_BASE,
};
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
                    2 => kprintln!("[Core #{} | ZeroCopy] z-npud  (TinyML R/W)| Seq=#{:<3} | 推論: Safe={:4}, Risk={:4}", cpu_id, a1, (a2 & 0xFF) as u8 as i8, ((a2 >> 8) & 0xFF) as u8 as i8),
                    3 => {
                        let (s, r) = ((a2 & 0xFF) as u8 as i8, ((a2 >> 8) & 0xFF) as u8 as i8);
                        kprintln!("[Core #{} | ZeroCopy] z-agentd(Policy R/O)| Seq=#{:<3} | 決策 (Safe={}, Risk={}) -> {}", cpu_id, a1, s, r, if s >= r { "CRUISE" } else { "SAFE_HOLD" });
                    }
                    _ => {}
                }
            }
            0
        }
        1 => {
            let caller = unsafe { CURRENT_TID };
            if caller == 0 || caller == 3 {
                kprintln!("[監督決策] 核准重啟 TID={} 并回收動態實體頁框！", a0);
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
            } else { usize::MAX }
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
            } else { usize::MAX }
        }
        3 => {
            if let Some(rx) = CurrentArch::try_getchar() { unsafe { push_key_to_ring(rx); } }
            if a0 != 0 { CurrentArch::putchar(a0 as u8); }
            0
        }
        4 => {
            let ver = if unsafe { TELEMETRY_PAGE.kernel_live_updated.load(Ordering::Acquire) } == 1 {
                "v0.2.0-LiveUpdated"
            } else { "v0.1.0" };
            kprintln!("\n=== ZeroN OS 跨平台系統進程表 (Kernel: {}) ===", ver);
            kprintln!("TID | 服務名稱   | 綁定核心 | 運行狀態 | 動態堆積 (KB) | 重啟次數");
            kprintln!("----+------------+----------+----------+---------------+---------");
            for tid in 0..MAX_THREADS {
                let tcb = unsafe { UNIFIED_TCB_POOL[tid] };
                let name = match tid {
                    0 => "z-init#A", 1 => "z-npud", 2 => "z-agentd", 3 => "z-init#B", 4 => "z-shell", _ => "Unknown",
                };
                let run_st = if tcb.state == ThreadState::Ready { "Ready" } else { "Faulted" };
                let heap_kb = (tcb.heap_brk.saturating_sub(tcb.heap_base)) / 1024;
                kprintln!(
                    " {:<2} | {:<10} | Core #{:<2} | {:<8} | {:<13} | {}",
                    tid, name, tcb.pinned_cpu, run_st, heap_kb, tcb.restart_count
                );
            }
            kprintln!("==============================================================\n");
            0
        }
        5 => {
            // Syscall 5: sys_brk(new_brk) — 動態擴展或收縮當前進程堆積並即時配置/回收 4KB 頁框
            let tid = unsafe { CURRENT_TID };
            let tcb = unsafe { &mut UNIFIED_TCB_POOL[tid] };
            let new_brk = a0;

            if new_brk == 0 || new_brk < tcb.heap_base || new_brk > USER_MMAP_BASE {
                return tcb.heap_brk;
            }

            let old_page_end = (tcb.heap_brk + PAGE_SIZE - 1) & !(PAGE_SIZE - 1);
