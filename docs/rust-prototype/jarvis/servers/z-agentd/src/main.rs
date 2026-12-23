#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::ptr::write_volatile;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_scxml::ScxmlRunner;
use zeron_syscall::sys_call3;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static ZAGENT_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

const SHARED_TENSOR_VA: usize = 0x0000_6000_0000;
const TELEMETRY_VA: usize = 0x0000_6000_1000;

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
    kernel_live_updated: AtomicU32,
    quiet_logs: AtomicU32,
    inject_agent_fault: AtomicU32,
}

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(restart_gen: usize) -> ! {
    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    let mut fsm = ScxmlRunner::from_scbin(ZAGENT_SCBIN, Some(&telem.last_states[2])).unwrap();
    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut last_decided = 0u64;

    loop {
        let cur_seq = shm.seq.load(Ordering::Acquire);
        if cur_seq != last_decided && fsm.current_state == 0 {
            let mut logits = 0u32;
            let mut is_safe = true;

            fsm.dispatch(0, |act_id, _st| {
                if act_id == 1 {
                    // 當使用者在 z-shell 輸入 `fault` 時，刻意寫入唯讀共享頁觸發 #PF 隔離！
                    if telem.inject_agent_fault.swap(0, Ordering::AcqRel) == 1 {
                        unsafe {
                            write_volatile(SHARED_TENSOR_VA as *mut u32, 0xDEAD_BEEF);
                        }
                    }
                    logits = shm.npu_logits_i8x2.load(Ordering::Acquire);
                    let safe_score = (logits & 0xFF) as u8 as i8;
                    let risk_score = ((logits >> 8) & 0xFF) as u8 as i8;
                    is_safe = safe_score >= risk_score;
                }
            });

            let decision_ev = if is_safe { 1 } else { 2 };
            fsm.dispatch(decision_ev, |_act_id, _st| unsafe {
                let _ = sys_call3(0, 3, cur_seq as usize, logits as usize);
            });

            let ack_ev = if is_safe { 3 } else { 4 };
            fsm.dispatch(ack_ev, |_act, _st| {});
            last_decided = cur_seq;
        }
        for _ in 0..1_000_000 {
            unsafe {
                asm!("pause");
            }
        }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe {
            asm!("pause");
        }
    }
}
