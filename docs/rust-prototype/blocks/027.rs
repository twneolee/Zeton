#![no_std]

pub type StateId = u16;
pub type EventId = u16;
pub type ActionId = u16;

/// SCXML 生命週期階段（對應流程圖上的 4 個精準停駐點）
#[repr(u8)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum ScxmlPhase {
    None = 0,
    OnEventReceive = 1, // 剛收到 Event
    OnExit = 2,         // 離開舊 State 的 onExit
    OnTransition = 3,   // 跨越 Transition 邊界
    OnEntry = 4,        // 進入新 State 的 onEntry
}

/// 由 z-debugd 透過唯讀共享記憶體映射給目標服務的「SCXML 除錯控制塊」
#[repr(C)]
pub struct ScxmlDebugControlBlock {
    /// 全域除錯開關：0 = 關閉（零開銷快速路徑），1 = 開啟中斷點比對，2 = 單步跳轉模式 (Step-Next-Phase)
    pub debug_mode: core::sync::atomic::AtomicU8,
    /// 目標中斷階段
    pub target_phase: ScxmlPhase,
    /// 目標 State ID（0xFFFF 代表不限特定 State，任何 State 皆停）
    pub target_state: StateId,
    /// 目標 Event ID（0xFFFF 代表不限特定 Event）
    pub target_event: EventId,

    // --- 以下欄位由狀態機即時寫入，供 z-debugd 黑盒子與視覺化介面即時讀取 ---
    pub last_state: StateId,
    pub last_event: EventId,
    pub last_phase: ScxmlPhase,
    pub transition_seq: u64, // 狀態跳轉序號（供時光機回溯比對）
}

impl ScxmlDebugControlBlock {
    /// 檢查當前是否命中開發者設定的 SCXML 語意中斷點
    #[inline(always)]
    pub fn check_and_trap(&mut self, phase: ScxmlPhase, state: StateId, event: EventId) {
        use core::sync::atomic::Ordering;

        // 1. 記錄即時遙測快照（讓 z-debugd 隨時知道程式正停在流程圖哪裡）
        self.last_phase = phase;
        self.last_state = state;
        self.last_event = event;

        let mode = self.debug_mode.load(Ordering::Acquire);
        if mode == 0 {
            return; // 正常運行模式：直接返回，零額外系統呼叫！
        }

        // 2. 單步模式 (mode == 2)：只要到達下一個 SCXML 生命週期節點就停下
        let hit_single_step = mode == 2;

        // 3. 條件中斷點模式 (mode == 1)：精準比對 Phase / State / Event
        let hit_breakpoint = mode == 1
            && self.target_phase == phase
            && (self.target_state == 0xFFFF || self.target_state == state)
            && (self.target_event == 0xFFFF || self.target_event == event);

        if hit_single_step || hit_breakpoint {
            // 觸發硬體除錯陷阱指令，ZeroN 微核心會立刻凍結此執行緒並通知 z-debugd！
            unsafe {
                #[cfg(target_arch = "riscv64")]
                core::arch::asm!("ebreak");

                #[cfg(target_arch = "aarch64")]
                core::arch::asm!("brk #0");
            }
        }
    }
}
