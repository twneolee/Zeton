#![no_std]
#![no_main]

use core::panic::PanicInfo;

// 引入由 build.rs 根據 z_init.scxml 自動生成的狀態機骨架與內建 .scbin 狀態表
include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static BUILTIN_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/z_init.scbin"));

/// 微核心透過 iretq 傳入的啟動資訊結構（位於預映射的唯讀記憶體頁）
#[repr(C)]
pub struct BootInfo {
    pub magic: u64,
    pub untyped_mem_paddr: usize,
    pub untyped_mem_size: usize,
    pub initrd_vaddr: usize,        // 打包好的所有 User Space 服務 ELF 映像區
    pub initrd_size: usize,
    pub override_scbin_vaddr: usize,// 若為非 0，代表載入期有傳入外部覆寫的 z_init.scbin！
    pub override_scbin_size: usize,
}

/// z-init 的執行期上下文（保存各服務的 Capability 憑證與狀態）
pub struct ZInitContext {
    pub boot_info: &'static BootInfo,
    pub debugd_ep_cap: usize,
    pub tensor_pool_cap: usize,
    pub actd_cap: usize,
    pub pending_event: Option<u16>, // 狀態內部產生的下一個事件
}

impl ZInitContext {
    fn emit(&mut self, ev: u16) {
        self.pending_event = Some(ev);
    }
}

/// =========================================================================
/// 👇 開發者唯一需要填寫的業務邏輯區（純填碼，完全依照 z_init.scxml 流程執行）
/// =========================================================================
impl ScxmlActions for ZInitContext {
    fn on_parse_boot_info(&mut self) {
        if self.boot_info.magic == 0x5A45_524F_4E4F_5321 { // "ZERONOS!"
            // 驗證初始記憶體池與 InitRD 映像有效
            self.emit(event_id::EV_BOOTINFO_OK);
        } else {
            self.emit(event_id::EV_BOOT_FAIL);
        }
    }

    fn on_spawn_debugd(&mut self) {
        // 1. 從 InitRD 取出 z-debugd ELF，分配獨立 VSpace 與 TCB
        // 2. 授予全域 Fault Endpoint 權能並啟動之
        self.debugd_ep_cap = 101; // 模擬取得的 Capability Slot
        self.emit(event_id::EV_SERVICE_READY);
    }

    fn on_spawn_tensor_pool(&mut self) {
        // 1. 劃分實體連續記憶體 (CMA) 頁框建立 z-tensor-pool
        // 2. 將其 Fault Endpoint 綁定至 self.debugd_ep_cap
        self.tensor_pool_cap = 102;
        self.emit(event_id::EV_SERVICE_READY);
    }

    fn on_spawn_actd(&mut self) {
        // 1. 僅授予馬達/致動器 MMIO 權能啟動 z-actd，確保硬體安全看門狗率先運行
        self.actd_cap = 103;
        self.emit(event_id::EV_SERVICE_READY);
    }

    fn on_spawn_hal_and_npu(&mut self) {
        // 1. 啟動 z-hald（僅授與感測器 MMIO + tensor_pool 寫入權）
        // 2. 啟動 z-npud（僅授與 NPU MMIO + tensor_pool 唯讀權）
        self.emit(event_id::EV_ALL_DRIVERS_READY);
    }

    fn on_spawn_agent_and_net(&mut self) {
        // 1. 啟動零硬體權限的 AI 大腦 z-agentd 與網路服務 z-netd
        // 2. z-init 主動吊銷自身多餘的 Untyped Memory 創造權，降權為純監控者
        self.emit(event_id::EV_SYSTEM_ONLINE);
    }

    fn on_enter_supervisor(&mut self) {
        // 系統全部上線！進入被動等待微核心 IPC / Fault 通知的穩態
    }

    fn on_restart_faulted_service(&mut self) {
        // 收到某個服務（如 z-hald 或 z-agentd）崩潰通知，在 5ms 內回收頁表並熱重啟
    }

    fn on_panic_halt(&mut self) {
        // 早期核心服務啟動失敗，通知微核心觸發安全停機或 Watchdog 重啟
        loop {
            unsafe { core::arch::asm!("pause"); }
        }
    }
}

/// =========================================================================
/// x86_64 User Space (Ring 3) 程式進入點：接收微核心 iretq 傳入的 RDI (boot_info_va)
/// =========================================================================
#[no_mangle]
pub extern "C" fn _start(boot_info_va: usize) -> ! {
    let boot_info = unsafe { &*(boot_info_va as *const BootInfo) };

    // 檢查載入期是否提供了外部覆寫的 SCXML 位元組碼
    let override_slice = if boot_info.override_scbin_vaddr != 0 && boot_info.override_scbin_size > 0 {
        Some(unsafe {
            core::slice::from_raw_parts(
                boot_info.override_scbin_vaddr as *const u8,
                boot_info.override_scbin_size,
            )
        })
    } else {
        None
    };

    let mut ctx = ZInitContext {
        boot_info,
        debugd_ep_cap: 0,
        tensor_pool_cap: 0,
        actd_cap: 0,
        pending_event: None,
    };

    // 啟動雙模 SCXML 狀態機（預設跑內建 BUILTIN_SCBIN，若有外部覆寫則熱替換）
    // 進入初始狀態 ParseBootInfo 並驅動整個開機瀑布流！
    run_scxml_loop(BUILTIN_SCBIN, override_slice, &mut ctx);
}

fn run_scxml_loop(_builtin: &[u8], _override_sm: Option<&[u8]>, ctx: &mut ZInitContext) -> ! {
    // 觸發初始狀態動作
    ctx.on_parse_boot_info();

    loop {
        if let Some(_ev) = ctx.pending_event.take() {
            // 查表推進狀態並執行對應的 ScxmlActions（與 DualModeStateMachine 對接）
            // dispatch_action(ctx, next_action_id);
        } else {
            // 進入穩態後，呼叫微核心 sys_ipc_recv() 休眠等待子服務異常通知
            // sys_ipc_recv();
            unsafe { core::arch::asm!("pause"); }
        }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe { core::arch::asm!("pause"); }
    }
}
