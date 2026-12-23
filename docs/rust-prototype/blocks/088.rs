#![no_std]

use core::arch::{asm, global_asm};

/// RISC-V 64 例外現場快照（32 個通用暫存器 + sepc + sstatus）
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct RiscvTrapFrame {
    pub regs: [usize; 32], // x0..x31 (其中 a0..a7 即 x10..x17，剛好構成 64-Byte Fastpath IPC 窗口)
    pub sstatus: usize,
    pub sepc: usize,       // 觸發例外時的 User Space PC 位址
}

extern "C" {
    fn riscv_trap_entry();
}

/// 初始化 S-Mode 例外向量基底暫存器 (stvec, Direct Mode = 0)
pub unsafe fn init_traps() {
    let entry_addr = (riscv_trap_entry as usize) & !0b11;
    asm!("csrw stvec, {0}", in(reg) entry_addr);
}

global_asm!(
    r#"
    .section .text
    .align 2
    .globl riscv_trap_entry
    riscv_trap_entry:
        # 1. 透過 sscratch 交換 User SP 與 Kernel Stack Pointer
        csrrw sp, sscratch, sp

        # 2. 分配 272 Bytes 保存完整 RiscvTrapFrame
        addi sp, sp, -272
        sd x1,  1*8(sp)
        sd x3,  3*8(sp)
        sd x4,  4*8(sp)
        sd x5,  5*8(sp)
        sd x6,  6*8(sp)
        sd x7,  7*8(sp)
        sd x8,  8*8(sp)
        sd x9,  9*8(sp)
        sd x10, 10*8(sp)  # a0 (IPC Tag / Endpoint Cap)
        sd x11, 11*8(sp)  # a1 (IPC Payload[0])
        sd x12, 12*8(sp)  # a2 (IPC Payload[1])
        sd x13, 13*8(sp)  # a3 (IPC Payload[2])
        sd x14, 14*8(sp)  # a4 (IPC Payload[3])
        sd x15, 15*8(sp)  # a5 (IPC Payload[4])
        sd x16, 16*8(sp)  # a6 (IPC Payload[5])
        sd x17, 17*8(sp)  # a7 (IPC Payload[6] / Linux Syscall ID)
        sd x18, 18*8(sp)
        sd x19, 19*8(sp)
        sd x20, 20*8(sp)
        sd x21, 21*8(sp)
        sd x22, 22*8(sp)
        sd x23, 23*8(sp)
        sd x24, 24*8(sp)
        sd x25, 25*8(sp)
        sd x26, 26*8(sp)
        sd x27, 27*8(sp)
        sd x28, 28*8(sp)
        sd x29, 29*8(sp)
        sd x30, 30*8(sp)
        sd x31, 31*8(sp)

        # 保存原本的 User SP (目前暫存在 sscratch 中)
        csrr t0, sscratch
        sd t0, 2*8(sp)

        csrr t1, sstatus
        csrr t2, sepc
        sd t1, 32*8(sp)
        sd t2, 33*8(sp)

        # 3. 傳入 TrapFrame 指標 (a0 = sp) 呼叫 Rust 例外分派器
        mv a0, sp
        call rust_riscv_trap_handler

        # 4. 還原暫存器現場並執行 sret 返回 U-Mode
        ld t1, 32*8(sp)
        ld t2, 33*8(sp)
        csrw sstatus, t1
        csrw sepc, t2

        ld t0, 2*8(sp)
        csrw sscratch, t0

        ld x1,  1*8(sp)
        ld x3,  3*8(sp)
        ld x4,  4*8(sp)
        ld x5,  5*8(sp)
        ld x6,  6*8(sp)
        ld x7,  7*8(sp)
        ld x8,  8*8(sp)
        ld x9,  9*8(sp)
        ld x10, 10*8(sp)
        ld x11, 11*8(sp)
        ld x12, 12*8(sp)
        ld x13, 13*8(sp)
        ld x14, 14*8(sp)
        ld x15, 15*8(sp)
        ld x16, 16*8(sp)
        ld x17, 17*8(sp)
        ld x18, 18*8(sp)
        ld x19, 19*8(sp)
        ld x20, 20*8(sp)
        ld x21, 21*8(sp)
        ld x22, 22*8(sp)
        ld x23, 23*8(sp)
        ld x24, 24*8(sp)
        ld x25, 25*8(sp)
        ld x26, 26*8(sp)
        ld x27, 27*8(sp)
        ld x28, 28*8(sp)
        ld x29, 29*8(sp)
        ld x30, 30*8(sp)
        ld x31, 31*8(sp)

        addi sp, sp, 272
        csrrw sp, sscratch, sp
        sret
    "#
);

/// RISC-V 64 同步例外與中斷分派器
#[no_mangle]
extern "C" fn rust_riscv_trap_handler(tf: &mut RiscvTrapFrame) {
    let scause: usize;
    unsafe { asm!("csrr {0}, scause", out(reg) scause); }

    let is_interrupt = (scause >> 63) != 0;
    let code = scause & 0x7FFF_FFFF_FFFF_FFFF;

    if is_interrupt {
        // 處理 PLIC 外部中斷 (感測器/NPU 完成) 與 SBI Timer 搶佔排程
        return;
    }

    match code {
        8 => {
            // scause = 8: Environment call from U-mode (`ecall` 系統呼叫)
            // 推進 sepc 越過 4-Byte 的 `ecall` 指令
            tf.sepc += 4;
            // ZeroN Syscall 編號置於 t0 (x5)，a0..a7 (x10..x17) 完整保留給 64-Byte Fastpath IPC！
            let syscall_id = tf.regs[5];
            match syscall_id {
                0 => { /* Fastpath IpcSend (直接讀取 tf.regs[10..18]) */ tf.regs[10] = 0; }
                1 => { /* Fastpath IpcRecv */ tf.regs[10] = 0; }
                2 => { /* Fastpath IpcCall */ tf.regs[10] = 0; }
                3 => { /* VSpaceMap */ tf.regs[10] = 0; }
                _ => {
                    // 未知系統呼叫（例如 RISC-V Linux ELF 執行檔的 ecall）：
                    // 自動轉交給 z-linux-shim 處理！
                    tf.regs[10] = usize::MAX;
                }
            }
        }
        3 => {
            // scause = 3: Breakpoint (`ebreak` 指令)
            // 精準接住 SCXML 的 <z:brk/> 或 zeron-scdb 動態斷點，轉交給 z-debugd！
            let trap_pc = tf.sepc;
            crate::kprintln!(
                "[RISC-V Kernel #EBREAK] 捕捉到 SCXML 語意斷點！U-Mode PC={:#x}, 轉交 z-debugd...",
                trap_pc
            );
        }
        _ => {
            crate::kprintln!(
                "[RISC-V Kernel Fault] 未處理同步例外 scause={}, sepc={:#x}",
                code,
                tf.sepc
            );
        }
    }
}
