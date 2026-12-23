from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART19 = {
    # 1. 更新 servers/z-init/z_init.scxml：加入 LiveKernelUpgrade 熱更新指揮狀態
    "servers/z-init/z_init.scxml": r'''<?xml version="1.0" encoding="UTF-8"?>
<scxml xmlns="http://w3.org" xmlns:z="https://zeron.os" version="1.0" initial="ParseBootInfo" name="ZInitTwinMachine">
  <state id="ParseBootInfo">
    <onentry><script>on_parse_boot_info()</script></onentry>
    <transition event="EV_ROLE_PRIMARY" target="SupervisorLoop"/>
    <transition event="EV_ROLE_WATCHER" target="WatchdogStandby"/>
  </state>
  <state id="SupervisorLoop">
    <onentry><script>on_enter_supervisor()</script></onentry>
    <transition event="EV_SERVICE_FAULT" target="RestartService"/>
    <transition event="EV_TRIGGER_KERNEL_UPGRADE" target="LiveKernelUpgrade"/>
  </state>
  <state id="RestartService">
    <onentry><script>on_restart_faulted_service()</script></onentry>
    <transition event="EV_RESTART_SUCCESS" target="SupervisorLoop"/>
  </state>
  <state id="WatchdogStandby">
    <onentry><script>on_enter_standby_watcher()</script></onentry>
    <transition event="EV_PRIMARY_DEAD" target="PromoteAndRespawn"/>
  </state>
  <state id="PromoteAndRespawn">
    <onentry><script>on_promote_and_respawn_peer()</script></onentry>
    <transition event="EV_PROMOTED_OK" target="SupervisorLoop"/>
  </state>
  <state id="LiveKernelUpgrade">
    <onentry><script>on_execute_live_kernel_swap()</script></onentry>
    <transition event="EV_UPGRADE_COMPLETE" target="SupervisorLoop"/>
  </state>
</scxml>''',

    # 2. 更新 servers/z-init/src/main.rs：在 Seq == 6 時主動觸發 Syscall 2 執行微核心原地熱更新測試！
    "servers/z-init/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::ptr::write_volatile;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_scxml::ScxmlRunner;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static ZINIT_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
const TELEMETRY_VA: usize     = 0x0000_6000_1000;

#[repr(C)]
struct SharedTensorCell {
    seq: AtomicU64,
    sensor_tensor_i8x4: AtomicU32,
    npu_logits_i8x2: AtomicU32,
}

#[repr(C)]
struct TelemetryPage {
    last_states: [AtomicU16; 8],
    fault_pending: AtomicU32,
    fault_tid: AtomicU32,
    fault_state: AtomicU32,
    active_primary_tid: AtomicU32,
    primary_heartbeat: AtomicU64,
    next_boot_role_is_watcher: AtomicU32,
    kernel_live_updated: AtomicU32, // 0 = v0.1.0 舊核心, 1 = 已完成熱升級至 v0.2.0
}

#[inline(always)]
fn report_ipc(my_tid: usize, seq: usize, packed: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize,
            in("rdi") if my_tid == 0 { 1usize } else { 4usize },
            in("rsi") seq,
            in("rdx") packed,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

#[inline(always)]
fn sys_supervisor_respawn(target_tid: usize, restart_gen: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 1usize,
            in("rdi") target_tid,
            in("rsi") restart_gen,
            in("rdx") 0usize,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

/// 監督者特權指令 (Syscall 2): 觸發微核心原地熱更新 (Live Kernel Swap)
#[inline(always)]
fn sys_live_kernel_update(target_version: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 2usize, // Syscall 2: Live Kernel Swap
            in("rdi") target_version,
            in("rsi") 0usize,
            in("rdx") 0usize,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
    }
}

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(boot_arg: usize) -> ! {
    let my_tid = boot_arg & 0xFF;
    let restart_gen = boot_arg >> 8;

    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    let mut fsm = ScxmlRunner::from_scbin(ZINIT_SCBIN, Some(&telem.last_states[my_tid])).unwrap();

    let start_as_watcher = if restart_gen == 0 {
        my_tid == 3
    } else {
        telem.next_boot_role_is_watcher.load(Ordering::Acquire) == 1
    };

    if start_as_watcher {
        fsm.dispatch(1, |_act, _st| {});
    } else {
        telem.active_primary_tid.store(my_tid as u32, Ordering::Release);
        fsm.dispatch(0, |_act, _st| {});
    }

    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut last_seen_hb = telem.primary_heartbeat.load(Ordering::Acquire);
    let mut stale_ticks = 0usize;
    let mut restart_counts = [0usize; 8];

    loop {
        if fsm.current_state == 1 {
            telem.primary_heartbeat.fetch_add(1, Ordering::Release);

            // 1. 監督普通服務故障
            if telem.fault_pending.load(Ordering::Acquire) == 1 {
                let bad_tid = telem.fault_tid.load(Ordering::Relaxed) as usize;
                if bad_tid != my_tid {
                    fsm.dispatch(2, |act_id, _st| {
                        if act_id == 2 && bad_tid < 8 {
                            restart_counts[bad_tid] += 1;
                            telem.fault_pending.store(0, Ordering::Release);
                            sys_supervisor_respawn(bad_tid, restart_counts[bad_tid]);
                        }
                    });
                    fsm.dispatch(3, |_act, _st| {});
                }
            }

            let cur_seq = shm.seq.load(Ordering::Acquire) + 1;

            // 2. 在 Seq == 6 且尚未熱更新過核心時，執行微核心原地熱更新測試！
            if cur_seq == 6 && telem.kernel_live_updated.load(Ordering::Acquire) == 0 {
                // 觸發 Event 6 (EV_TRIGGER_KERNEL_UPGRADE) -> 進入 LiveKernelUpgrade 狀態
                fsm.dispatch(6, |_act_id, _st| {
                    sys_live_kernel_update(2); // 命令將微核心原地升級至 v0.2.0！
                });
                // 新核心接管後從此處無縫返回，跳回 SupervisorLoop 繼續正常運作！
                fsm.dispatch(7, |_act, _st| {});
            }

            // Seq == 5 時模擬第一代主力故障，驗證雙生切換
            if my_tid == 0 && restart_gen == 0 && cur_seq == 5 {
                unsafe { write_volatile(0x0000_0000_0000_0000 as *mut u32, 0xDEAD); }
            }

            let tensor: [i8; 4] = if cur_seq == 3 { [-40, 80, -30, 90] } else { [40, -10, 50, -20] };
            let packed_in = u32::from_le_bytes([tensor[0] as u8, tensor[1] as u8, tensor[2] as u8, tensor[3] as u8]);
            shm.sensor_tensor_i8x4.store(packed_in, Ordering::Relaxed);
            shm.seq.store(cur_seq, Ordering::Release);
            report_ipc(my_tid, cur_seq as usize, packed_in as usize);

            for _ in 0..2_500_000 { unsafe { asm!("pause"); } }
        } else if fsm.current_state == 3 {
            let peer_tid = if my_tid == 0 { 3 } else { 0 };
            let is_peer_faulted = telem.fault_pending.load(Ordering::Acquire) == 1
                && (telem.fault_tid.load(Ordering::Relaxed) as usize) == peer_tid;

            let cur_hb = telem.primary_heartbeat.load(Ordering::Acquire);
            if cur_hb == last_seen_hb {
                stale_ticks += 1;
            } else {
                last_seen_hb = cur_hb;
                stale_ticks = 0;
            }

            if is_peer_faulted || stale_ticks > 8 {
                fsm.dispatch(4, |act_id, _st| {
                    if act_id == 4 {
                        telem.active_primary_tid.store(my_tid as u32, Ordering::Release);
                        telem.fault_pending.store(0, Ordering::Release);
                        telem.next_boot_role_is_watcher.store(1, Ordering::Release);
                        restart_counts[peer_tid] += 1;
                        let next_arg = (restart_counts[peer_tid] << 8) | peer_tid;
                        sys_supervisor_respawn(peer_tid, next_arg);
                    }
                });
                fsm.dispatch(5, |_act, _st| {});
            }

            for _ in 0..1_000_000 { unsafe { asm!("pause"); } }
        }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! { loop { unsafe { asm!("pause"); } } }
''',

    # 3. 更新 sched.rs：新增 quiesce_lapic_timer() 供熱更新交接前靜默硬體時脈中斷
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
pub const MAX_THREADS: usize = 4;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum ThreadState {
    Ready,
    Faulted,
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
