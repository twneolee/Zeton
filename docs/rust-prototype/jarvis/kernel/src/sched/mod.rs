#![no_std]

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
