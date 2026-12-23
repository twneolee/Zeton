#![no_std]
#![no_main]

use core::panic::PanicInfo;
use zeron_syscall::sys_ipc_send;
use zeron_tensor_ring::ZeroCopyTensorRing;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static BUILTIN_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/agentd.scbin"));

pub struct AgentServiceCtx<'a> {
    pub npu_out_ring: ZeroCopyTensorRing<'a>, // 唯讀共享記憶體視圖（無任何硬體 MMIO 權限！）
    pub actd_ep_cap: usize,
    pub target_velocity: i32,
    pub target_steering: i32,
    pub pending_event: Option<u16>,
}

impl<'a> ScxmlActions for AgentServiceCtx<'a> {
    fn on_enter_observing(&mut self) {
        // 等待 z-npud 發來 EV_INFERENCE_DONE
    }

    fn on_enter_reasoning(&mut self) {
        // 1. 零拷貝讀取 z-npud 產出的潛在特徵向量
        if let Some((_desc, embedding_bytes)) = self.npu_out_ring.try_peek_read_slot() {
            let scene_code = embedding_bytes.first().copied().unwrap_or(0);

            // 2. 決策邏輯與確定性安全護欄 (Safety Guardrail)
            if scene_code == 0x42 {
                self.target_velocity = 120; // 安全巡航速度 (cm/s)
                self.target_steering = 0;
                self.pending_event = Some(event_id::EV_ACTION_APPROVED);
            } else {
                // 偵測到未知或高風險障礙物，觸發安全護欄否決
                self.target_velocity = 0;
                self.pending_event = Some(event_id::EV_SAFETY_VETO);
            }

            // 3. 釋放槽位供 z-npud 繼續寫入下一幀推論結果
            self.npu_out_ring.release_read_slot();
        }
    }

    fn on_enter_acting(&mut self) {
        // 透過 64-Byte Fastpath IPC 將結構化控制向量直送高即時服務 z-actd
        let cmd_payload = [
            1usize, // CMD_MOVE
            self.target_velocity as usize,
            self.target_steering as usize,
            0xCAFE_BABE, // 心跳安全簽章 (刷新 z-actd 硬體看門狗)
            0, 0, 0,
        ];
        unsafe {
            let _ = sys_ipc_send(self.actd_ep_cap, &cmd_payload);
        }
        self.pending_event = Some(event_id::EV_ACT_COMPLETE);
    }

    fn on_enter_safe_hold(&mut self) {
        // 發送緊急煞車/安全懸停指令給 z-actd
        let stop_payload = [0usize, 0, 0, 0xCAFE_BABE, 0, 0, 0];
        unsafe {
            let _ = sys_ipc_send(self.actd_ep_cap, &stop_payload);
        }
        self.pending_event = Some(event_id::EV_HOLD_ACK);
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe { core::arch::asm!("pause"); }
    }
}
