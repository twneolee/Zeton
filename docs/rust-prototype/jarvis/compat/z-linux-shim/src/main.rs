#![no_std]
#![no_main]

mod syscall_table;

use core::panic::PanicInfo;
use syscall_table::LinuxSandboxEnv;

include!(concat!(env!("OUT_DIR"), "/scxml_gen.rs"));
static BUILTIN_SCBIN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/linux_shim.scbin"));

pub struct ShimContext {
    pub env: LinuxSandboxEnv,
    pub trapped_syscall_nr: usize,
    pub trapped_args: [usize; 6],
    pub pending_event: Option<u16>,
}

impl ScxmlActions for ShimContext {
    fn on_load_linux_elf(&mut self) {
        // 1. 解析 Linux ELF64 Program Headers (PT_LOAD)，透過 sys_vspace_map 載入程式碼與資料段
        // 2. 在使用者堆疊頂端佈置 argc, argv, envp 與 AT_PAGESZ=4096 等 Auxiliary Vector
        // 3. 啟動 Guest 執行緒並轉移至 RunningNative 狀態
        self.pending_event = Some(event_id::EV_ELF_READY);
    }

    fn on_wait_syscall_trap(&mut self) {
        // 呼叫微核心 sys_ipc_recv() 阻塞等待 Guest 執行緒觸發未知系統呼叫例外
        // 微核心會把 Guest 的暫存器快照 (nr + args[0..6]) 透過 64B Fastpath IPC 傳入
    }

    fn on_translate_syscall(&mut self) {
        // 執行系統呼叫翻譯
        let ret = self.env.dispatch_linux_syscall(self.trapped_syscall_nr, self.trapped_args);

        if self.env.exit_code.is_some() {
            self.pending_event = Some(event_id::EV_PROCESS_EXIT);
        } else {
            // 1. 將 Linux 格式回傳值 (ret) 寫回 Guest 的 RAX / x0 / a0 暫存器
            // 2. 呼叫微核心恢復 Guest 執行緒繼續原生運行
            self.pending_event = Some(event_id::EV_SYSCALL_DONE);
        }
    }

    fn on_cleanup_sandbox(&mut self) {
        // 釋放 Guest 頁表與 Capability，向 z-init 回報沙盒已安全關閉
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe { core::arch::asm!("pause"); }
    }
}
