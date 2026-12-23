#![no_std]
#![no_main]

use core::arch::asm;
use core::panic::PanicInfo;
use core::sync::atomic::{AtomicU16, AtomicU32, AtomicU64, Ordering};
use zeron_scxml::ScxmlRunner;
use zeron_syscall::sys_call3;
use zeron_tiny_infer::TinyEdgeModel;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static ZNPUD_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/service.scbin"));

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
}

static NPU_W1_INT8: [i8; 16] = [
    64, 32, -16, 8, -32, 64, 16, -8, 16, 16, 64, 32, -64, -32, 16, 64,
];
static NPU_W2_INT8: [i8; 8] = [48, -32, 64, -16, -48, 64, -32, 64];
static TINY_NPU_MODEL: TinyEdgeModel = TinyEdgeModel {
    w1: &NPU_W1_INT8,
    w2: &NPU_W2_INT8,
    scale1_q16: 1024,
    scale2_q16: 1024,
};

#[no_mangle]
#[link_section = ".text.entry"]
pub extern "C" fn _start(_arg: usize) -> ! {
    let telem = unsafe { &*(TELEMETRY_VA as *const TelemetryPage) };
    let mut fsm = ScxmlRunner::from_scbin(ZNPUD_SCBIN, Some(&telem.last_states[1])).unwrap();
    let shm = unsafe { &*(SHARED_TENSOR_VA as *const SharedTensorCell) };
    let mut last_seen = 0u64;
    let mut latest_packed_out = 0u32;

    loop {
        let cur_seq = shm.seq.load(Ordering::Acquire);
        if cur_seq != last_seen && fsm.current_state == 0 {
            fsm.dispatch(0, |act_id, _st| {
                if act_id == 1 {
                    let raw = shm.sensor_tensor_i8x4.load(Ordering::Relaxed).to_le_bytes();
                    let input_i8 = [raw[0] as i8, raw[1] as i8, raw[2] as i8, raw[3] as i8];
                    let mut hidden = [0i8; 4];
                    let mut logits = [0i8; 2];
                    TINY_NPU_MODEL.forward(&input_i8, &mut hidden, &mut logits);
                    latest_packed_out =
                        u32::from_le_bytes([logits[0] as u8, logits[1] as u8, 0, 0]);
                }
            });

            fsm.dispatch(1, |act_id, _st| {
                if act_id == 2 {
                    shm.npu_logits_i8x2
                        .store(latest_packed_out, Ordering::Release);
                    unsafe {
                        let _ = sys_call3(0, 2, cur_seq as usize, latest_packed_out as usize);
                    }
                }
            });

            fsm.dispatch(2, |_act, _st| {});
            last_seen = cur_seq;
        }
        for _ in 0..500_000 {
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
