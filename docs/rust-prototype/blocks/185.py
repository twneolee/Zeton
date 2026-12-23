from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART18 = {
    # 1. 更新 servers/z-init/z_init.scxml：加入 WatchdogStandby (守望狀態) 與 PromoteToPrimary (接管主權)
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
</scxml>''',

    # 2. 更新 servers/z-init/src/main.rs：實現雙生互備角色切換、心跳監看與無縫主權交接！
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
    // 新增：雙生 z-init 互備協調欄位
    active_primary_tid: AtomicU32, // 當前擔任主力的 TID (0 或 3)
    primary_heartbeat: AtomicU64,  // 主力心跳計數器
    next_boot_role_is_watcher: AtomicU32, // 指示重啟後的實例應擔任 Watcher(1) 還是 Primary(0)
}

#[inline(always)]
fn report_ipc(my_tid: usize, seq: usize, packed: usize) {
    unsafe {
        asm!(
            "syscall",
            in("rax") 0usize,
            in("rdi") if my_tid == 0 { 1usize } else { 4usize }, // 1 = z-init#A, 4 = z-init#B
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

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(boot_arg: usize) -> ! {
    // 解析啟動參數: 低 8 位為自己的 TID (0 或 3)，高 8 位為重啟代數
    let my_tid = boot_arg & 0xFF;
    let restart_gen = boot_arg >> 8;

    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    let mut fsm = ScxmlRunner::from_scbin(ZINIT_SCBIN, Some(&telem.last_states[my_tid])).unwrap();

    // 決定初始角色：首次啟動時 TID=0 為 Primary，TID=3 為 Watcher；
    // 若是被同伴拉起的重生實例，則自動轉任為 Watcher 守護接手的同伴！
    let start_as_watcher = if restart_gen == 0 {
        my_tid == 3
    } else {
        telem.next_boot_role_is_watcher.load(Ordering::Acquire) == 1
    };

    if start_as_watcher {
        fsm.dispatch(1, |_act, _st| {}); // Event 1 (EV_ROLE_WATCHER) -> 進入 WatchdogStandby(3)
    } else {
        telem.active_primary_tid.store(my_tid as u32, Ordering::Release);
        fsm.dispatch(0, |_act, _st| {}); // Event 0 (EV_ROLE_PRIMARY) -> 進入 SupervisorLoop(1)
    }

    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut last_seen_hb = telem.primary_heartbeat.load(Ordering::Acquire);
    let mut stale_ticks = 0usize;
    let mut restart_counts = [0usize; 8];

    loop {
        // ====================================================================
        // 模式 A：主力總管模式 (SupervisorLoop, State == 1)
        // ====================================================================
        if fsm.current_state == 1 {
            // 1. 持續發送活體心跳，讓另一隻 Watcher 知道自己還活著
            telem.primary_heartbeat.fetch_add(1, Ordering::Release);

            // 2. 監督其他普通服務 (如 z-agentd TID=2) 是否發生故障
            if telem.fault_pending.load(Ordering::Acquire) == 1 {
                let bad_tid = telem.fault_tid.load(Ordering::Relaxed) as usize;
                if bad_tid != my_tid {
                    fsm.dispatch(2, |act_id, _st| { // EV_SERVICE_FAULT -> RestartService(2)
                        if act_id == 2 && bad_tid < 8 {
                            restart_counts[bad_tid] += 1;
                            telem.fault_pending.store(0, Ordering::Release);
                            sys_supervisor_respawn(bad_tid, restart_counts[bad_tid]);
                        }
                    });
                    fsm.dispatch(3, |_act, _st| {}); // EV_RESTART_SUCCESS -> SupervisorLoop(1)
                }
            }

            // 3. 接續上一個主力的序號繼續生產張量 (無縫接軌，序號不歸零！)
            let cur_seq = shm.seq.load(Ordering::Acquire) + 1;

            // 模擬故障注入：在第 5 幀時，第一代主力 (TID=0, restart_gen==0) 發生意外記憶體越界崩潰！
            if my_tid == 0 && restart_gen == 0 && cur_seq == 5 {
                unsafe { write_volatile(0x0000_0000_0000_0000 as *mut u32, 0xDEAD); } // 觸發 #PF 崩潰！
            }

            let tensor: [i8; 4] = if cur_seq == 3 { [-40, 80, -30, 90] } else { [40, -10, 50, -20] };
            let packed_in = u32::from_le_bytes([tensor[0] as u8, tensor[1] as u8, tensor[2] as u8, tensor[3] as u8]);
            shm.sensor_tensor_i8x4.store(packed_in, Ordering::Relaxed);
            shm.seq.store(cur_seq, Ordering::Release);
            report_ipc(my_tid, cur_seq as usize, packed_in as usize);

            for _ in 0..2_500_000 { unsafe { asm!("pause"); } }
        }
        // ====================================================================
        // 模式 B：備援守望者模式 (WatchdogStandby, State == 3)
        // ====================================================================
        else if fsm.current_state == 3 {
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

            // 一旦偵測到主力 z-init 觸發 #PF 被凍結 (或心跳連續停滯)，立刻啟動無縫接管！
            if is_peer_faulted || stale_ticks > 8 {
                // 觸發 Event 4 (EV_PRIMARY_DEAD) -> 進入 PromoteAndRespawn(4)
                fsm.dispatch(4, |act_id, _st| {
                    if act_id == 4 {
                        // 1. 宣示接手主權！
                        telem.active_primary_tid.store(my_tid as u32, Ordering::Release);
                        telem.fault_pending.store(0, Ordering::Release);

                        // 2. 指示重啟後的舊主力降級轉型為新的 Watcher 守護自己
                        telem.next_boot_role_is_watcher.store(1, Ordering::Release);
                        restart_counts[peer_tid] += 1;
                        let next_arg = (restart_counts[peer_tid] << 8) | peer_tid;
                        sys_supervisor_respawn(peer_tid, next_arg);
                    }
                });

                // 觸發 Event 5 (EV_PROMOTED_OK) -> 正式晉升為 SupervisorLoop(1) 接管全系統！
                fsm.dispatch(5, |_act, _st| {});
            }

            for _ in 0..1_000_000 { unsafe { asm!("pause"); } }
        }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! { loop { unsafe { asm!("pause"); } } }
''',

    # 3. 更新 sched.rs：將 MAX_THREADS 擴充為 4 (TID 0=z-init#A, TID 1=z-npud, TID 2=z-agentd, TID 3=z-init#B Watcher)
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
