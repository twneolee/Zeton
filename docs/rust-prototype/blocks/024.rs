#![no_std]

pub type StateId = u16;
pub type EventId = u16;
pub type ActionId = u16;

pub const SCBIN_MAGIC: u32 = 0x5A4E_534D; // "ZNSM" (ZeroN State Machine)

/// 緊湊型狀態機二進位標頭（可內建於 .rodata 或由載入器透過共享記憶體傳入）
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ScbinHeader {
    pub magic: u32,
    pub version: u16,
    pub initial_state: StateId,
    pub state_count: u16,
    pub transition_count: u16,
    pub max_action_id: ActionId,
}

/// 單條狀態轉移規則（固定 8 Bytes，CPU 快取極度友善）
#[repr(C)]
#[derive(Clone, Copy)]
pub struct TransitionRule {
    pub from_state: StateId,
    pub event_id: EventId,
    pub to_state: StateId,
    pub on_entry_action: ActionId, // 0xFFFF 代表無動作
}

/// 雙模狀態機運行器：支援「編譯期內建」與「載入期熱替換」
pub struct DualModeStateMachine<'a, Ctx> {
    current_state: StateId,
    rules: &'a [TransitionRule],
    actions: &'a [fn(&mut Ctx)],
}

impl<'a, Ctx> DualModeStateMachine<'a, Ctx> {
    /// 從二進位位元組切片載入（來源可以是 include_bytes! 內建，也可以是載入器傳入的新版本）
    pub fn from_bytes(
        builtin_bytes: &'a [u8],
        override_bytes: Option<&'a [u8]>,
        actions: &'a [fn(&mut Ctx)],
        ctx: &mut Ctx,
    ) -> Result<Self, &'static str> {
        // 優先嘗試驗證並使用「載入期外部替換的 SCXML」，若無或驗證失敗則安全退回「內建版本」
        let active_bytes = match override_bytes {
            Some(ext) if Self::validate(ext, actions.len()).is_ok() => ext,
            _ => {
                Self::validate(builtin_bytes, actions.len())?;
                builtin_bytes
            }
        };

        let header = unsafe { &*(active_bytes.as_ptr() as *const ScbinHeader) };
        let rules_ptr = unsafe {
            active_bytes.as_ptr().add(core::mem::size_of::<ScbinHeader>()) as *const TransitionRule
        };
        let rules = unsafe { core::slice::from_raw_parts(rules_ptr, header.transition_count as usize) };

        let sm = Self {
            current_state: header.initial_state,
            rules,
            actions,
        };

        // 執行初始狀態的進入動作 (預設 Action 0)
        if !actions.is_empty() {
            (actions[0])(ctx);
        }
        Ok(sm)
    }

    /// 嚴格安全驗證：確保外部換入的 SCXML 狀態表不會越界呼叫非法函式
    fn validate(bytes: &[u8], action_table_len: usize) -> Result<(), &'static str> {
        if bytes.len() < core::mem::size_of::<ScbinHeader>() {
            return Err("SCBIN too short");
        }
        let header = unsafe { &*(bytes.as_ptr() as *const ScbinHeader) };
        if header.magic != SCBIN_MAGIC {
            return Err("Invalid SCBIN magic");
        }
        if (header.max_action_id as usize) >= action_table_len {
            return Err("SCBIN references out-of-bounds Action ID");
        }
        let expected_len = core::mem::size_of::<ScbinHeader>()
            + (header.transition_count as usize) * core::mem::size_of::<TransitionRule>();
        if bytes.len() < expected_len {
            return Err("SCBIN truncated");
        }
        Ok(())
    }

    /// 接收來自 ZeroN Fastpath IPC 的事件並推進狀態機
    pub fn dispatch(&mut self, event_id: EventId, ctx: &mut Ctx) -> StateId {
        for rule in self.rules {
            if rule.from_state == self.current_state && rule.event_id == event_id {
                self.current_state = rule.to_state;
                let act_idx = rule.on_entry_action as usize;
                if act_idx < self.actions.len() {
                    (self.actions[act_idx])(ctx);
                }
                break;
            }
        }
        self.current_state
    }
}
