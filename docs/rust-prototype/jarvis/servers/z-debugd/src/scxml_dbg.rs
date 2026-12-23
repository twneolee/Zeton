#![no_std]

use core::sync::atomic::{AtomicU8, Ordering};

pub type StateId = u16;
pub type EventId = u16;

/// SCXML 生命週期階段（對應流程圖上的 4 個精準停駐點）
#[repr(u8)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum ScxmlPhase {
    None = 0,
    OnEventReceive = 1, // 剛收到 Event
    OnExit = 2,         // 離開舊 State 的 onExit
    OnTransition = 3,   // 跨越特定 Transition 線段
    OnEntry = 4,        // 進入新 State 的 onEntry
}

/// 除錯器控制模式
#[repr(u8)]
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum DebugRunMode {
    Running = 0,          // 正常全速運行（目標服務零開銷）
    ConditionalBreak = 1, // 條件中斷點模式（比對 target_phase / state / event）
    StepNextPhase = 2,    // 單步執行：停在下一個 SCXML 生命週期階段 (onExit -> Transition -> onEntry)
    StepNextState = 3,    // 單步狀態：直接執行完當前狀態動作，停在下一個新 State 的 onEntry！
}

/// 跨行程共享記憶體控制塊（由 z-debugd 讀寫，目標服務狀態機唯讀/寫遙測）
#[repr(C)]
pub struct ScxmlDebugControlBlock {
    pub debug_mode: AtomicU8,
    pub target_phase: ScxmlPhase,
    pub target_state: StateId, // 0xFFFF = Wildcard (任意 State)
    pub target_event: EventId, // 0xFFFF = Wildcard (任意 Event)

    // --- 以下為目標服務即時寫入的黑盒子遙測區 ---
    pub current_state: StateId,
    pub last_event: EventId,
    pub current_phase: ScxmlPhase,
    pub transition_seq: u64,
}

/// z-debugd 持有的單一目標服務除錯 Session
pub struct ScxmlDebugSession<'a> {
    pub service_name: &'a str,
    pub tcb_cap: usize,                          // 目標服務執行緒控制塊 Capability（用於凍結/恢復）
    pub ctrl_block: &'a mut ScxmlDebugControlBlock, // 共享除錯控制頁
    pub state_names: &'a [&'a str],              // 從符號表載入的 State 名稱對照表
    pub event_names: &'a [&'a str],              // 從符號表載入的 Event 名稱對照表
    pub is_halted: bool,
}

impl<'a> ScxmlDebugSession<'a> {
    /// 1. 設定語意中斷點：停在指定 State 的 onEntry / onExit，或指定 Event / Transition
    pub fn set_breakpoint(
        &mut self,
        phase: ScxmlPhase,
        state_name: Option<&str>,
        event_name: Option<&str>,
    ) -> Result<(), &'static str> {
        let state_id = match state_name {
            Some(name) => self.resolve_state_id(name).ok_or("找不到指定的 State 名稱")?,
            None => 0xFFFF,
        };
        let event_id = match event_name {
            Some(name) => self.resolve_event_id(name).ok_or("找不到指定的 Event 名稱")?,
            None => 0xFFFF,
        };

        self.ctrl_block.target_phase = phase;
        self.ctrl_block.target_state = state_id;
        self.ctrl_block.target_event = event_id;
        self.ctrl_block
            .debug_mode
            .store(DebugRunMode::ConditionalBreak as u8, Ordering::Release);
        Ok(())
    }

    /// 2. 清除所有動態中斷點並恢復全速運行
    pub fn clear_and_continue(&mut self) {
        self.ctrl_block
            .debug_mode
            .store(DebugRunMode::Running as u8, Ordering::Release);
        self.resume_target_thread();
    }

    /// 3. 單步跳轉到「下一個 SCXML 生命週期階段」（例如：onExit -> Transition -> onEntry）
    pub fn step_next_phase(&mut self) {
        self.ctrl_block
            .debug_mode
            .store(DebugRunMode::StepNextPhase as u8, Ordering::Release);
        self.resume_target_thread();
    }

    /// 4. 單步跳轉到「下一個新 State 的 onEntry」
    pub fn step_next_state(&mut self) {
        self.ctrl_block.target_phase = ScxmlPhase::OnEntry;
        self.ctrl_block.target_state = 0xFFFF;
        self.ctrl_block.target_event = 0xFFFF;
        self.ctrl_block
            .debug_mode
            .store(DebugRunMode::ConditionalBreak as u8, Ordering::Release);
        self.resume_target_thread();
    }

    /// 5. 當微核心透過 Fault Endpoint 通知目標觸發硬體斷點 (int3 / <z:brk/>) 時呼叫
    pub fn on_target_trapped(&mut self) -> ScxmlTrapReport<'a> {
        self.is_halted = true;
        let st_id = self.ctrl_block.current_state as usize;
        let ev_id = self.ctrl_block.last_event as usize;

        ScxmlTrapReport {
            service_name: self.service_name,
            state_name: self.state_names.get(st_id).copied().unwrap_or("<UnknownState>"),
            event_name: self.event_names.get(ev_id).copied().unwrap_or("<None>"),
            phase: self.ctrl_block.current_phase,
            seq: self.ctrl_block.transition_seq,
        }
    }

    fn resume_target_thread(&mut self) {
        if self.is_halted {
            self.is_halted = false;
            // 呼叫 ZeroN 微核心系統呼叫：將指令指標 RIP/PC 越過 int3 (1 byte) 並喚醒執行緒
            // sys_tcb_resume_from_breakpoint(self.tcb_cap);
        }
    }

    fn resolve_state_id(&self, name: &str) -> Option<StateId> {
        self.state_names.iter().position(|&s| s == name).map(|i| i as u16)
    }

    fn resolve_event_id(&self, name: &str) -> Option<EventId> {
        self.event_names.iter().position(|&e| e == name).map(|i| i as u16)
    }
}

/// 回報給開發機 CLI 除錯器的精準狀態快照
pub struct ScxmlTrapReport<'a> {
    pub service_name: &'a str,
    pub state_name: &'a str,
    pub event_name: &'a str,
    pub phase: ScxmlPhase,
    pub seq: u64,
}
