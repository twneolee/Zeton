// 1. 編譯期自動由 build.rs 產生並內建進執行檔的預設狀態表
static BUILTIN_SCXML: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/npud.scbin"));

// 2. 開發者只需填寫每個 State 的業務邏輯函式
fn state_idle(_ctx: &mut NpuCtx) { /* 等待張量 */ }
fn state_inferencing(_ctx: &mut NpuCtx) { /* 啟動 NPU DMA */ }
fn state_publishing(_ctx: &mut NpuCtx) { /* 發送 Fastpath IPC 通知 */ }

static ACTION_TABLE: [fn(&mut NpuCtx); 3] = [
    state_idle,
    state_inferencing,
    state_publishing,
];

pub fn service_main(override_scxml_slice: Option<&[u8]>) {
    let mut ctx = NpuCtx::default();
    // 3. 啟動時自動判斷：有傳入新版 SCXML 就用新的，沒傳入就零開銷跑內建版！
    let mut sm = DualModeStateMachine::from_bytes(
        BUILTIN_SCXML,
        override_scxml_slice,
        &ACTION_TABLE,
        &mut ctx,
    ).expect("Failed to init SCXML state machine");

    // 4. 主迴圈：收到微核心 IPC 事件就直接丟進狀態機
    // loop { let ev = sys_ipc_recv(); sm.dispatch(ev, &mut ctx); }
}
