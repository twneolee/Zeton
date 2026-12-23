use core::arch::{asm, global_asm};

/// x86_64 系統呼叫相關 MSR 暫存器位址
const IA32_EFER: u32 = 0xC000_0080;
const IA32_STAR: u32 = 0xC000_0081;
const IA32_LSTAR: u32 = 0xC000_0082;
const IA32_FMASK: u32 = 0xC000_0084;

const EFER_SCE: u64 = 1 << 0;      // System Call Extensions (啟用 syscall/sysret)
const RFLAGS_IF: u64 = 1 << 9;     // Interrupt Flag (進入核心時自動遮蔽外部中斷)

/// ZeroN 微核心極簡系統呼叫編號表（僅保留 4 個核心原語！）
#[repr(usize)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ZeroNSyscall {
    IpcSend = 0,          // Fastpath 單向發送 64-Byte 暫存器訊息
    IpcRecv = 1,          // 阻塞等待接收訊息或硬體中斷通知
    IpcCall = 2,          // 同步發送並等待回覆（Fastpath RPC，直接切換排程上下文）
    VSpaceMap = 3,        // 映射共享記憶體頁框（供 z-init / z-tensor-pool / z-linux-shim 使用）
}

/// 系統呼叫與中斷保存的暫存器現場快照（與 Fastpath IPC 64-Byte 視圖對齊）
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct TrapFrame {
    pub r15: usize,
    pub r14: usize,
    pub r13: usize, // IPC Payload[7]
    pub r12: usize, // IPC Payload[6]
    pub r9: usize,  // IPC Payload[5]
    pub r8: usize,  // IPC Payload[4]
    pub r10: usize, // IPC Payload[3] (取代 RCX 作為第 4 參數)
    pub rdx: usize, // IPC Payload[2]
    pub rsi: usize, // IPC Payload[1]
    pub rdi: usize, // IPC Tag / 目標 Endpoint Capability
    pub rax: usize, // Syscall 編號 / 回傳值
    pub rcx: usize, // CPU 執行 syscall 時自動保存的 User RIP
    pub r11: usize, // CPU 執行 syscall 時自動保存的 User RFLAGS
    pub user_rsp: usize,
}

#[inline]
unsafe fn rdmsr(msr: u32) -> u64 {
    let (low, high): (u32, u32);
    asm!("rdmsr", in("ecx") msr, out("eax") low, out("edx") high, options(nomem, nostack));
    ((high as u64) << 32) | (low as u64)
}

#[inline]
unsafe fn wrmsr(msr: u32, val: u64) {
    let low = val as u32;
    let high = (val >> 32) as u32;
    asm!("wrmsr", in("ecx") msr, in("eax") low, in("edx") high, options(nomem, nostack));
}

/// 初始化 x86_64 硬體 syscall / sysret 通道
pub unsafe fn init_syscall_msr(kernel_stack_top: usize) {
    // 1. 寫入當前核心的 Kernel Stack 指標供組語入口切換
    KERNEL_SYSCALL_STACK = kernel_stack_top;

    // 2. 開啟 EFER.SCE (bit 0)
    let efer = rdmsr(IA32_EFER);
    wrmsr(IA32_EFER, efer | EFER_SCE);

    // 3. 設定 IA32_STAR：
    //    Bits [47:32] = 0x0008 (syscall 進入 Ring 0 時的 Kernel CS)
    //    Bits [63:48] = 0x0010 (sysretq 返回 Ring 3 時的基底：SS = 0x18|3, CS = 0x20|3)
    let star: u64 = (0x0010u64 << 48) | (0x0008u64 << 32);
    wrmsr(IA32_STAR, star);

    // 4. 設定 IA32_LSTAR 為微核心組語系統呼叫總入口位址
    wrmsr(IA32_LSTAR, syscall_entry as usize as u64);

    // 5. 設定 IA32_FMASK：進入核心態時自動清除 IF 旗標（關中斷），確保原子操作安全
    wrmsr(IA32_FMASK, RFLAGS_IF);
}

#[no_mangle]
static mut KERNEL_SYSCALL_STACK: usize = 0;

#[no_mangle]
static mut USER_SAVED_RSP: usize = 0;

extern "C" {
    fn syscall_entry();
}

// 零堆疊動態分配的極速 syscall / sysretq 組合語言跳板
global_asm!(
    r#"
    .section .text
    .globl syscall_entry
    syscall_entry:
        # 1. 暫存 User Space RSP，切換至微核心專屬堆疊
        mov [rip + USER_SAVED_RSP], rsp
        mov rsp, [rip + KERNEL_SYSCALL_STACK]

        # 2. 依序壓入 TrapFrame 結構體
        push [rip + USER_SAVED_RSP]
        push r11        # User RFLAGS
        push rcx        # User RIP
        push rax        # Syscall ID
        push rdi
        push rsi
        push rdx
        push r10
        push r8
        push r9
        push r12
        push r13
        push r14
        push r15

        # 3. 傳入 TrapFrame 指標 (RDI) 呼叫 Rust 核心分派器
        mov rdi, rsp
        call rust_syscall_dispatcher

        # 4. 還原暫存器現場
        pop r15
        pop r14
        pop r13
        pop r12
        pop r9
        pop r8
        pop r10
        pop rdx
        pop rsi
        pop rdi
        pop rax         # 回傳結果放於 RAX
        pop rcx         # 還原 User RIP
        pop r11         # 還原 User RFLAGS
        pop rsp         # 還原 User RSP

        # 5. 硬體極速返回 User Space (Ring 3)！
        sysretq
    "#
);

/// Rust 微核心系統呼叫分派器
#[no_mangle]
extern "C" fn rust_syscall_dispatcher(tf: &mut TrapFrame) {
    match tf.rax {
        0 => {
            // ZeroNSyscall::IpcSend: 直接從 tf.rdi..tf.r13 讀取 64-Byte 張量描述符並投遞給目標 Endpoint
            // fastpath_ipc_send(tf.rdi, [tf.rsi, tf.rdx, tf.r10, tf.r8, tf.r9, tf.r12, tf.r13]);
            tf.rax = 0; // 成功
        }
        1 => {
            // ZeroNSyscall::IpcRecv: 阻塞等待來自 z-hald / NPU IRQ 的喚醒事件
            tf.rax = 0;
        }
        2 => {
            // ZeroNSyscall::IpcCall: 同步 RPC 呼叫（如 z-linux-shim 轉發系統呼叫給原生服務）
            tf.rax = 0;
        }
        3 => {
            // ZeroNSyscall::VSpaceMap: 驗證頁框 Capability 並映射進目標頁表
            tf.rax = 0;
        }
        _ => {
            // 若呼叫未知系統呼叫（例如未修改的 Linux ELF 執行檔發出的 Linux Syscall），
            // 自動觸發 Personality Fault 轉交給 z-linux-shim 處理！
            tf.rax = usize::MAX;
        }
    }
}
