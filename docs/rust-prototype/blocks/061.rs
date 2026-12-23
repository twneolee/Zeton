#![no_std]
use core::arch::asm;

/// 向目標 Endpoint 發送 64-Byte Fastpath IPC 訊息（純暫存器傳遞，零記憶體拷貝）
#[inline(always)]
pub unsafe fn sys_ipc_send(endpoint_cap: usize, payload: &[usize; 7]) -> usize {
    let ret: usize;
    asm!(
        "syscall",
        inlateout("rax") 0usize => ret,   // Syscall ID 0 = IpcSend
        in("rdi") endpoint_cap,
        in("rsi") payload[0],
        in("rdx") payload[1],
        in("r10") payload[2],
        in("r8")  payload[3],
        in("r9")  payload[4],
        in("r12") payload[5],
        in("r13") payload[6],
        out("rcx") _, // syscall 指令會覆寫 RCX 與 R11
        out("r11") _,
        options(nostack, preserves_flags)
    );
    ret
}
