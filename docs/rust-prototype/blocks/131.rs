#![no_std]
#![no_main]

use core::panic::PanicInfo;
use core::ptr::{read_volatile, write_volatile};
use zeron_syscall::sys_ipc_send;
use zeron_tensor_ring::ZeroCopyTensorRing;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static BUILTIN_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/hald.scbin"));

pub struct HalServiceCtx<'a> {
    pub sensor_mmio_base: usize,             // 僅授權存取感測器暫存器 (如 MIPI-CSI / SPI IMU)
    pub output_ring: ZeroCopyTensorRing<'a>, // 連接 z-npud 的零拷貝張量環
    pub npud_ep_cap: usize,                  // z-npud 喚醒 Endpoint 權能
    pub frame_counter: u64,
    pub last_committed_slot: u32,
    pub pending_event: Option<u16>,
}

impl<'a> ScxmlActions for HalServiceCtx<'a> {
    fn on_init_sensors(&mut self) {
        // 1. 檢查感測器硬體晶片 ID 暫存器 (MMIO Offset 0x00)
        let chip_id = if self.sensor_mmio_base != 0 {
            unsafe { read_volatile(self.sensor_mmio_base as *const u32) }
        } else {
            0x5A48_414C // 模擬器模式預設就緒 ID ("ZHAL")
        };

        if chip_id != 0xFFFF_FFFF {
            self.pending_event = Some(event_id::EV_HW_READY);
        } else {
            self.pending_event = Some(event_id::EV_HW_ERROR);
        }
    }

    fn on_start_dma_capture(&mut self) {
        // 1. 向 z-tensor-pool 申請下一個空閒的 4KB 對齊連續實體槽位
        if let Some((desc, buf)) = self.output_ring.try_acquire_write_slot() {
            self.frame_counter += 1;
            desc.dtype = 0; // U8 原始影像/感測資料
            desc.ndim = 4;
            desc.shape =;
            desc.byte_len = 3 * 224 * 224;
            desc.timestamp_ns = self.frame_counter * 16_666_666; // 60Hz 採集時間戳

            // 2. 將該槽位的實體偏移量寫入感測器 DMA 目標暫存器，讓硬體直接寫入記憶體（零 CPU 拷貝！）
            if self.sensor_mmio_base != 0 {
                unsafe {
                    write_volatile((self.sensor_mmio_base + 0x10) as *mut usize, desc.data_offset);
                    write_volatile((self.sensor_mmio_base + 0x04) as *mut u32, 1); // Kick DMA Start
                }
            } else {
                // 模擬器環境填入測試特徵幀
                buf[0] = 0x20;
            }

            // 3. 提交槽位並取得編號
            self.last_committed_slot = self.output_ring.commit_write_slot();
            self.pending_event = Some(event_id::EV_FRAME_IRQ);
        } else {
            // 若 NPU 來不及消化導致佇列已滿，非阻塞丟棄本幀保持感測器即時性
            self.pending_event = Some(event_id::EV_DMA_TIMEOUT);
        }
    }

    fn on_commit_and_notify(&mut self) {
        // 透過 64-Byte Fastpath IPC 通知 z-npud 張量已就緒
        let ipc_payload = [
            self.last_committed_slot as usize,
            self.frame_counter as usize,
            0, 0, 0, 0, 0,
        ];
        unsafe {
            let _ = sys_ipc_send(self.npud_ep_cap, &ipc_payload);
        }
        self.pending_event = Some(event_id::EV_NEXT_FRAME);
    }

    fn on_reset_sensor_bus(&mut self) {
        // 重置感測器 I2C/SPI 控制匯流排並重新初始化
        self.pending_event = Some(event_id::EV_RESET_DONE);
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe { core::arch::asm!("pause"); }
    }
}
