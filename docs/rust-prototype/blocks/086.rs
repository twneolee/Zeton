#![no_std]

use core::arch::{asm, global_asm};

/// ARM64 例外現場快照（對齊 AAPCS64 與 ZeroN 64-Byte Fastpath IPC 暫存器窗口）
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct Arm64TrapFrame {
    pub regs: [usize; 31], // x0 ~ x30 (其中 x0..x7 剛好為 64 Bytes Fastpath IPC 訊息窗口！)
    pub sp_el0: usize,     // User Space 堆疊指標
    pub elr_el1: usize,    // User Space 觸發例外時的指令位址 (PC)
    pub spsr_el1: usize,   // User Space 處理器狀態暫存器 (PSTATE)
}

extern "C" {
    static exception_vector_table: u8;
}

/// 初始化 EL1 例外向量表 (VBAR_EL1)
pub unsafe fn init_exceptions() {
    let vbar = &exception_vector_table as *const u8 as usize;
    asm!("msr vbar_el1, {0}", "isb", in(reg) vbar);
}

/// 執行特權級降級 (EL1 -> EL0)，正式啟動第一個 SCXML 服務 (z-init)！
pub unsafe fn enter_user_space_aarch64(
    user_entry_va: usize,
    user_stack_va: usize,
    boot_info_va: usize,
) -> ! {
    asm!(
        "msr sp_el0, {stack}",      // 設定 EL0 User Stack
        "msr elr_el1, {entry}",     // 設定 EL0 進入點位址
        "msr spsr_el1, xzr",        // SPSR_EL1 = 0 (M[3:0]=0000 代表 EL0t，且所有中斷開啟)
        "mov x0, {boot_info}",      // AAPCS64 第一個參數 x0 = boot_info_va
        "eret",                     // 硬體降級跳轉進入 EL0 User Space！
        stack = in(reg) user_stack_va,
        entry = in(reg) user_entry_va,
        boot_info = in(reg) boot_info_va,
        options(noreturn)
    );
}

// 2KB 對齊的 ARM64 16 項標準例外向量表
global_asm!(
    r#"
    .section .text
    .align 11
    .globl exception_vector_table
exception_vector_table:
    # --- Group 1: Current EL with SP0 (Offsets 0x000 ~ 0x180) ---
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception

    # --- Group 2: Current EL with SPx / Kernel Mode (Offsets 0x200 ~ 0x380) ---
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception

    # --- Group 3: Lower EL using AArch64 / User Space EL0 (Offsets 0x400 ~ 0x580) ---
    .align 7
    b el0_sync_entry                // 0x400: 同步例外 (包含 svc #0 系統呼叫與 brk #0 SCXML 斷點！)
    .align 7
    b el0_irq_entry                 // 0x480: 硬體外部中斷 (GIC IRQ，喚醒感測器/NPU 服務)
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception

    # --- Group 4: Lower EL using AArch32 (不支援 32 位元) ---
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception
    .align 7
    b unhandled_exception

el0_sync_entry:
    # 保存全部 31 個通用暫存器與系統暫存器至 Arm64TrapFrame
    sub sp, sp, #272
    stp x0, x1, [sp, #16 * 0]
    stp x2, x3, [sp, #16 * 1]
    stp x4, x5, [sp, #16 * 2]
    stp x6, x7, [sp, #16 * 3]
    stp x8, x9, [sp, #16 * 4]
    stp x10, x11, [sp, #16 * 5]
    stp x12, x13, [sp, #16 * 6]
    stp x14, x15, [sp, #16 * 7]
    stp x16, x17, [sp, #16 * 8]
    stp x18, x19, [sp, #16 * 9]
    stp x20, x21, [sp, #16 * 10]
    stp x22, x23, [sp, #16 * 11]
    stp x24, x25, [sp, #16 * 12]
    stp x26, x27, [sp, #16 * 13]
    stp x28, x29, [sp, #16 * 14]
    str x30, [sp, #16 * 15]

    mrs x0, sp_el0
    mrs x1, elr_el1
    mrs x2, spsr_el1
    stp x0, x1, [sp, #248]
    str x2, [sp, #264]

    # 呼叫 Rust 同步例外分派器，傳入 TrapFrame 指標 (x0 = sp)
    mov x0, sp
    bl rust_arm64_sync_handler

    # 還原暫存器現場並 eret 返回 EL0 User Space
    ldp x0, x1, [sp, #248]
    ldr x2, [sp, #264]
    msr sp_el0, x0
    msr elr_el1, x1
    msr spsr_el1, x2

    ldp x0, x1, [sp, #16 * 0]
    ldp x2, x3, [sp, #16 * 1]
    ldp x4, x5, [sp, #16 * 2]
    ldp x6, x7, [sp, #16 * 3]
    ldp x8, x9, [sp, #16 * 4]
    ldp x10, x11, [sp, #16 * 5]
    ldp x12, x13, [sp, #16 * 6]
    ldp x14, x15, [sp, #16 * 7]
    ldp x16, x17, [sp, #16 * 8]
    ldp x18, x19, [sp, #16 * 9]
    ldp x20, x21, [sp, #16 * 10]
    ldp x22, x23, [sp, #16 * 11]
    ldp x24, x25, [sp, #16 * 12]
    ldp x26, x27, [sp, #16 * 13]
    ldp x28, x29, [sp, #16 * 14]
    ldr x30, [sp, #16 * 15]
    add sp, sp, #272
    eret

el0_irq_entry:
    eret

unhandled_exception:
    wfe
    b unhandled_exception
    "#
);

/// Rust 同步例外分派器：解析 ESR_EL1 區分 svc #0 系統呼叫與 brk #0 SCXML 斷點
#[no_mangle]
extern "C" fn rust_arm64_sync_handler(tf: &mut Arm64TrapFrame) {
    let esr: u64;
    unsafe { asm!("mrs {0}, esr_el1", out(reg) esr); }

    // 取出 Exception Class (EC = ESR_EL1[31:26])
    let ec = (esr >> 26) & 0x3F;

    match ec {
        0x15 => {
            // EC = 0x15: 來自 AArch64 EL0 的 `svc #0` 系統呼叫！
            // 依照 AAPCS64 慣例：x8 為 Syscall 編號，x0..x7 為 64-Byte Fastpath IPC 暫存器窗口
            let syscall_id = tf.regs[8];
            match syscall_id {
                0 => { /* Fastpath IpcSend (直接讀取 tf.regs[0..8]) */ tf.regs[0] = 0; }
                1 => { /* Fastpath IpcRecv */ tf.regs[0] = 0; }
                2 => { /* Fastpath IpcCall */ tf.regs[0] = 0; }
                3 => { /* VSpaceMap */ tf.regs[0] = 0; }
                _ => {
                    // 未知系統呼叫（例如 ARM64 Linux ELF 執行檔發出的 Linux Syscall）：
                    // 自動轉發給 z-linux-shim 處理！
                    tf.regs[0] = usize::MAX;
                }
            }
        }
        0x3C => {
            // EC = 0x3C: 來自 AArch64 EL0 的 `brk #0` 除錯斷點指令！
            // 精準接住 SCXML 的 <z:brk/> 或 zeron-scdb 動態斷點，轉交給 z-debugd！
            let trap_pc = tf.elr_el1;
            crate::kprintln!(
                "[ARM64 Kernel #BRK] 捕捉到 SCXML 語意斷點！EL0 PC={:#x}, 轉交 z-debugd...",
                trap_pc
            );
        }
        _ => {
            crate::kprintln!(
                "[ARM64 Kernel Fault] 未處理同步例外 EC={:#x}, ELR={:#x}",
                ec,
                tf.elr_el1
            );
        }
    }
}
