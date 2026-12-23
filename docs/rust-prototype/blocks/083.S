.section .text.boot
.globl _start

_start:
    # 1. 保存 Bootloader 傳入的 x0 (Device Tree .dtb 實體位址)
    mov x19, x0

    # 2. 讀取 MPIDR_EL1 判斷核心編號，僅保留 Primary Core (Core 0) 繼續啟動，其餘進入休眠等待 PSCI 喚醒
    mrs x0, mpidr_el1
    and x0, x0, #0xFF
    cbnz x0, secondary_halt

    # 3. 檢查當前特權等級 (CurrentEL bits [3:2])
    mrs x0, CurrentEL
    lsr x0, x0, #2
    cmp x0, #2
    b.ne el1_entry                  // 若已經在 EL1，直接跳轉

    # --- 若處於 EL2 (Hypervisor 模式)，設定環境並降級至 EL1 ---
    # 設定 HCR_EL2.RW = 1 (bit 31)，確保 EL1 運行於 64-bit AArch64 模式
    mov x0, #(1 << 31)
    msr hcr_el2, x0

    # 允許 EL1 存取實體計時器 (CNTHCTL_EL2)
    mrs x0, cnthctl_el2
    orr x0, x0, #3
    msr cnthctl_el2, x0
    msr cntvoff_el2, xzr

    # 設定 SPSR_EL2：遮蔽 DAIF 中斷 (0x3C0) 並指定返回目標為 EL1h (0x5)
    mov x0, #0x3C5
    msr spsr_el2, x0

    # 設定 ELR_EL2 為 el1_entry 位址，執行 eret 完成 EL2 -> EL1 降級！
    adr x0, el1_entry
    msr elr_el2, x0
    eret

el1_entry:
    # 4. 關閉所有中斷 (DAIF)
    msr daifset, #0xF

    # 5. 開啟 FP / NEON 向量運算單元 (CPACR_EL1.FPEN = 0b11, bits [21:20])
    mov x0, #(3 << 20)
    msr cpacr_el1, x0
    isb

    # 6. 設定 EL1 核心啟動堆疊指標 (SP_EL1)
    ldr x0, =boot_stack_top
    mov sp, x0

    # 7. 還原 DTB 位址至第一參數 x0，跳轉進入 Rust 核心主入口 init_kernel(dtb_addr)
    mov x0, x19
    bl init_kernel

secondary_halt:
    wfe
    b secondary_halt

.section .bss.stack
.align 12
boot_stack_bottom:
    .space 4096 * 16                // 預留 64KB 核心啟動堆疊
boot_stack_top:
