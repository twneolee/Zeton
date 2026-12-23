#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::ptr::write_volatile;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_scxml::ScxmlRunner;
use zeron_syscall::sys_call3;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static ZINIT_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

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
        telem
            .active_primary_tid
            .store(my_tid as u32, Ordering::Release);
        fsm.dispatch(0, |_act, _st| {});
    }

    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut last_seen_hb = telem.primary_heartbeat.load(Ordering::Acquire);
    let mut stale_ticks = 0usize;
    let mut restart_counts = [0usize; 8];

    loop {
        if fsm.current_state == 1 {
            telem.primary_heartbeat.fetch_add(1, Ordering::Release);

            if telem.fault_pending.load(Ordering::Acquire) == 1 {
                let bad_tid = telem.fault_tid.load(Ordering::Relaxed) as usize;
                if bad_tid != my_tid {
                    fsm.dispatch(2, |act_id, _st| {
                        if act_id == 2 && bad_tid < 8 {
                            restart_counts[bad_tid] += 1;
                            telem.fault_pending.store(0, Ordering::Release);
                            unsafe {
                                let _ = sys_call3(1, bad_tid, restart_counts[bad_tid], 0);
                            }
                        }
                    });
                    fsm.dispatch(3, |_act, _st| {});
                }
            }
            let cur_seq = shm.seq.load(Ordering::Acquire) + 1;

            if cur_seq == 6 && telem.kernel_live_updated.load(Ordering::Acquire) == 0 {
                fsm.dispatch(6, |_act, _st| unsafe {
                    let _ = sys_call3(2, 2, 0, 0);
                });
                fsm.dispatch(7, |_act, _st| {});
            }

            if my_tid == 0 && restart_gen == 0 && cur_seq == 5 {
                unsafe {
                    write_volatile(0x0000_0000_0000_0000 as *mut u32, 0xDEAD);
                }
            }

            let tensor: [i8; 4] = if cur_seq == 3 {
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

            shm.seq.store(cur_seq, Ordering::Release);

            let svc_tag = if my_tid == 0 { 1usize } else { 4usize };
            unsafe {
                let _ = sys_call3(0, svc_tag, cur_seq as usize, packed_in as usize);
            }

            for _ in 0..2_500_000 {
                unsafe {
                    asm!("pause");
                }
            }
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
                        telem
                            .active_primary_tid
                            .store(my_tid as u32, Ordering::Release);
                        telem.fault_pending.store(0, Ordering::Release);

                        telem.next_boot_role_is_watcher.store(1, Ordering::Release);
                        restart_counts[peer_tid] += 1;
                        let next_arg = (restart_counts[peer_tid] << 8) | peer_tid;
                        unsafe {
                            let _ = sys_call3(1, peer_tid, next_arg, 0);
                        }
                    }
                });
                fsm.dispatch(5, |_act, _st| {});
            }

            for _ in 0..1_000_000 {
                unsafe {
                    asm!("pause");
                }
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
