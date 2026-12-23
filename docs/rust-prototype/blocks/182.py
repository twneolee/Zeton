from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART17 = {
    # 1. 更新 servers/z-init/z_init.scxml：加入 RestartService 監督重啟狀態與事件流轉！
    "servers/z-init/z_init.scxml": r'''<?xml version="1.0" encoding="UTF-8"?>
<scxml xmlns="http://w3.org" xmlns:z="https://zeron.os" version="1.0" initial="ParseBootInfo" name="ZInitMachine">
  <state id="ParseBootInfo">
    <onentry><script>on_parse_boot_info()</script></onentry>
    <transition event="EV_BOOTINFO_OK" target="SupervisorLoop"/>
  </state>
  <state id="SupervisorLoop">
    <onentry><script>on_enter_supervisor()</script></onentry>
    <transition event="EV_SERVICE_FAULT" target="RestartService"/>
  </state>
  <state id="RestartService">
    <onentry><script>on_restart_faulted_service()</script></onentry>
    <transition event="EV_RESTART_SUCCESS" target="SupervisorLoop"/>
  </state>
</scxml>''',

    # 2. 更新 servers/z-init/src/main.rs：監督 Fault Mailbox，透過 SCXML RestartService 決策並呼叫 Syscall 1 重啟！
    "servers/z-init/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_scxml::ScxmlRunner;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static ZINIT_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
const TELEMETRY_VA: usize     = 0x0000_6000_1000;
const MAX_ALLOWED_RESTARTS: usize = 3;

#[repr(C)]
struct SharedTensorCell {
    seq: AtomicU64,
    sensor_tensor_i8x4: AtomicU32,
    npu_logits_i8x2: AtomicU32,
}

/// 位於 0x6000_1000 的黑盒子狀態遙測與故障通報信箱
#[repr(C)]
struct TelemetryPage {
    last_states: [AtomicU16; 8],
    fault_pending: AtomicU32, // 0 = 正常, 1 = 微核心凍結了某個違規服務等待 z-init 裁決
    fault_tid: AtomicU32,     // 發生故障的服務編號 (TID)
    fault_state: AtomicU32,   // 故障當下的 SCXML State ID
}

#[inline(always)]
fn report_ipc(seq: usize, packed: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize, // Syscall 0: 狀態/資料日誌上報
            in("rdi") 1usize, // Service ID 1 = z-init
            in("rsi") seq,
            in("rdx") packed,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

/// 監督者專用控制系統呼叫 (Syscall 1): 命令微核心將指定 TID 的服務重置並恢復排程
#[inline(always)]
fn sys_supervisor_respawn(target_tid: usize, restart_count: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 1usize, // Syscall 1: Respawn Service TCB
            in("rdi") target_tid,
            in("rsi") restart_count,
            in("rdx") 0usize,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(_arg: usize) -> ! {
    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    let mut fsm = ScxmlRunner::from_scbin(ZINIT_SCBIN, Some(&telem.last_states[0])).unwrap();
    fsm.dispatch(0, |_act, _st| {}); // ParseBootInfo(0) -> SupervisorLoop(1)

    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut counter = 1u64;
    let mut restart_counts = [0usize; 8];

    loop {
        // 1. 監督者巡檢：檢查微核心是否凍結了某個違規服務並投遞了故障警報！
        if telem.fault_pending.load(Ordering::Acquire) == 1 && fsm.current_state == 1 {
            let bad_tid = telem.fault_tid.load(Ordering::Relaxed) as usize;

            // 觸發 Event 1 (EV_SERVICE_FAULT) -> z-init 狀態機進入 RestartService(2)！
            fsm.dispatch(1, |act_id, _st| {
                if act_id == 2 && bad_tid < 8 {
                    restart_counts[bad_tid] += 1;
                    let cnt = restart_counts[bad_tid];
                    if cnt <= MAX_ALLOWED_RESTARTS {
                        // 策略核准：清空故障信箱並呼叫 Syscall 1 命令微核心熱重啟該服務！
                        telem.fault_pending.store(0, Ordering::Release);
                        sys_supervisor_respawn(bad_tid, cnt);
                    }
                }
            });

            // 觸發 Event 2 (EV_RESTART_SUCCESS) -> 回到 SupervisorLoop(1)
            fsm.dispatch(2, |_act, _st| {});
        }

        // 2. 正常生產者業務：週期性產生感測張量
        if fsm.current_state == 1 {
            let tensor: [i8; 4] = if counter == 3 { [-40, 80, -30, 90] } else { [40, -10, 50, -20] };
            let packed_in = u32::from_le_bytes([tensor[0] as u8, tensor[1] as u8, tensor[2] as u8, tensor[3] as u8]);
            shm.sensor_tensor_i8x4.store(packed_in, Ordering::Relaxed);
            shm.seq.store(counter, Ordering::Release);
            report_ipc(counter as usize, packed_in as usize);
            counter += 1;
        }

        for _ in 0..2_500_000 { unsafe { asm!("pause"); } }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! { loop { unsafe { asm!("pause"); } } }
''',

    # 3. 更新 kernel/src/arch/x86_64/sched.rs：加入 ThreadState (Ready / Faulted)，支援凍結故障服務與受控重啟！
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

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum ThreadState {
    Ready,
    Faulted, // 已被微核心凍結，排程器不再分配時間片，等待 z-init 監督者裁決
}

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
    pub pinned_cpu: usize,
    pub state: ThreadState,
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
            state: ThreadState::Ready,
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
        tcb.state = ThreadState::Ready;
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

/// 尋找下一個綁定在 BSP (Core 0) 且處於 Ready 狀態的健康服務（自動跳過 Faulted 凍結服務）
unsafe fn next_ready_bsp_tid(cur: usize) -> usize {
    for step in 1..=MAX_THREADS {
        let cand = (cur + step) % MAX_THREADS;
        if TCB_LIST[cand].pinned_cpu == 0 && TCB_LIST[cand].state == ThreadState::Ready {
            return cand;
        }
    }
    0 // 保底返回 z-init (TID=0)
}

/// 機制 1（微核心執行）：僅凍結當前違規服務並立即切換至健康服務（不擅自重啟）
pub unsafe fn freeze_faulted_and_yield(fault_frame: *mut InterruptFrame) -> usize {
    let fault_tid = CURRENT_TID;
    TCB_LIST[fault_tid].state = ThreadState::Faulted;

    CURRENT_TID = next_ready_bsp_tid(fault_tid);
    *fault_frame = TCB_LIST[CURRENT_TID].frame;
    switch_cr3(TCB_LIST[CURRENT_TID].cr3);

    fault_tid
}

/// 機制 2（受 z-init 監督者命令執行）：重置指定 TID 的現場並重新標記為 Ready 恢復排程
pub unsafe fn supervisor_respawn_tcb(target_tid: usize, restart_gen: usize) {
    if target_tid < MAX_THREADS {
        let old = TCB_LIST[target_tid];
        let mut fresh = ThreadControlBlock::new_ring3(
            old.init_entry,
            old.init_stack,
            restart_gen,
            old.cr3,
            old.pinned_cpu,
        );
        fresh.restart_count = restart_gen;
        TCB_LIST[target_tid] = fresh;
    }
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
