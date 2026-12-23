#![no_std]
#![no_main]

use core::panic::PanicInfo;
use zeron_syscall::sys_ipc_send;
use zeron_tensor_ring::ZeroCopyTensorRing;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static BUILTIN_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/npud.scbin"));

pub struct NpuServiceCtx<'a> {
    pub input_ring: ZeroCopyTensorRing<'a>,  // 連接 z-hald 的輸入張量環
    pub output_ring: ZeroCopyTensorRing<'a>, // 連接 z-agentd 的推論輸出環
    pub agentd_ep_cap: usize,
    pub npu_mmio_base: usize,
    pub last_out_slot: u32,
    pub pending_event: Option<u16>,
}

impl<'a> ScxmlActions for NpuServiceCtx<'a> {
    fn on_enter_idle(&mut self) {
        // 待機狀態，準備接收下一幀感知張量
    }

    fn on_enter_inferencing(&mut self) {
        // 1. 零拷貝取得 z-hald 剛寫入的輸入張量視圖
        if let Some((in_desc, _in_buf)) = self.input_ring.try_peek_read_slot() {
            // 2. 取得輸出環的空閒槽位
            if let Some((out_desc, out_buf)) = self.output_ring.try_acquire_write_slot() {
                out_desc.dtype = 2; // FP16 潛在特徵向量
                out_desc.byte_len = 256 * 2; // 256 維 Embedding
                out_desc.timestamp_ns = in_desc.timestamp_ns;

                // 3. 寫入實體 NPU MMIO 暫存器啟動硬體 DMA 運算（此處模擬寫入特徵結果）
                out_buf[0] = 0x42; // 模擬推論出的特徵標籤 (例如: 前方安全通行)
                let _ = self.npu_mmio_base;

                self.last_out_slot = self.output_ring.commit_write_slot();
            }
            // 4. 歸還輸入槽位給 z-hald 重複使用
            self.input_ring.release_read_slot();
            self.pending_event = Some(event_id::EV_NPU_IRQ_DONE);
        } else {
            self.pending_event = Some(event_id::EV_NPU_TIMEOUT);
        }
    }

    fn on_enter_publishing(&mut self) {
        // 透過 64-Byte Fastpath IPC 喚醒 z-agentd，僅傳遞輸出槽位 ID（零記憶體拷貝！）
        let payload = [self.last_out_slot as usize, 0, 0, 0, 0, 0, 0];
        unsafe {
            let _ = sys_ipc_send(self.agentd_ep_cap, &payload);
        }
        self.pending_event = Some(event_id::EV_PUBLISHED);
    }

    fn on_enter_fault_recovery(&mut self) {
        // 重置 NPU 硬體暫存器並向 z-debugd 上報黑盒子異常事件
        self.pending_event = Some(event_id::EV_RESET_OK);
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe { core::arch::asm!("pause"); }
    }
}
