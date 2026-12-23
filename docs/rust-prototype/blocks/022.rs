#![no_std]

/// [由 build.rs 根據 npud.scxml 自動生成]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ZnpudState {
    Idle,
    Inferencing,
    Publishing,
    FaultRecovery,
}

/// [由 build.rs 根據 npud.scxml 自動生成]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ZnpudEvent {
    EvTensorReady { slot_id: usize },
    EvReloadModel,
    EvNpuIrqDone,
    EvNpuTimeout,
    EvPublished,
    EvResetOk,
}

/// [由 build.rs 自動生成之開發者介面：你只需要把每個 State 的邏輯填進這裡！]
pub trait ZnpudActions {
    fn on_enter_idle(&mut self);
    fn on_enter_inferencing(&mut self, slot_id: usize);
    fn on_enter_publishing(&mut self);
    fn on_enter_fault_recovery(&mut self);
}

/// =========================================================================
/// 👇 開發者唯一需要編寫的業務邏輯區（純填碼，完全不用管狀態跳轉與 IPC 迴圈）
/// =========================================================================
pub struct MyNpuDriver {
    pub current_slot: usize,
    pub npu_mmio_base: usize,
}

impl ZnpudActions for MyNpuDriver {
    fn on_enter_idle(&mut self) {
        // 1. 準備好接收下一幀張量，無需額外操作
    }

    fn on_enter_inferencing(&mut self, slot_id: usize) {
        // 2. 寫入 NPU MMIO 暫存器，直接指向 z-tensor-pool 的零拷貝位址啟動推論
        self.current_slot = slot_id;
        // start_npu_dma(self.npu_mmio_base, slot_id);
    }

    fn on_enter_publishing(&mut self) {
        // 3. NPU 中斷觸發後，發送 Fastpath IPC 喚醒 z-agentd 讀取結果
        // sys_ipc_send(AGENTD_CAP, self.current_slot);
    }

    fn on_enter_fault_recovery(&mut self) {
        // 4. 若 NPU 卡死，重置硬體暫存器並向 z-debugd 回報黑盒子事件
        // reset_npu_hardware(self.npu_mmio_base);
    }
}
