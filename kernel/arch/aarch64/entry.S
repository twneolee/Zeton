// Zeton kernel entry (aarch64)
// 進入時：x0 = BootInfo*（由開機程式／模擬器準備），EL1、MMU 關閉、中斷遮罩
// 若從 EL2 進入（QEMU -machine virtualization=on、實體開發板的 UEFI），先降到 EL1。
    .section .text.entry, "ax"
    .global _start
    .type _start, @function
_start:
    mov     x19, x0                 // 保存 BootInfo*
    mrs     x1, CurrentEL
    lsr     x1, x1, #2
    cmp     x1, #2
    b.ne    1f
    // EL2 → EL1：EL1 為 AArch64、不攔截計時器，ERET 到 1:
    mov     x1, #(1 << 31)          // HCR_EL2.RW
    msr     hcr_el2, x1
    mov     x1, #3
    msr     cnthctl_el2, x1
    msr     cntvoff_el2, xzr
    mov     x1, #0x3c5              // EL1h，DAIF 全遮罩
    msr     spsr_el2, x1
    adr     x1, 1f
    msr     elr_el2, x1
    eret
1:  ldr     x1, =kernel_stack_top
    mov     sp, x1
    ldr     x1, =zeton_vectors
    msr     vbar_el1, x1
    isb
    mov     x29, xzr
    mov     x30, xzr
    mov     x0, x19
    bl      kmain                   // x0 原封不動傳入
2:  wfi
    b       2b

// ---- 例外向量表（2 KB 對齊，16 個入口各 0x80 bytes）----
// 目前只把同步例外／SError 的 ESR、ELR、FAR 印出來後停住；IRQ 直接返回（還沒有中斷控制器驅動）。
.macro VEC kind
    .balign 0x80
    sub     sp, sp, #16
    stp     x0, x30, [sp]
    mov     x0, #\kind
    b       zeton_vector_common
.endm

    .balign 0x800
    .global zeton_vectors
zeton_vectors:
    VEC 0   // EL1t sync
    VEC 1   // EL1t IRQ
    VEC 2   // EL1t FIQ
    VEC 3   // EL1t SError
    VEC 0   // EL1h sync
    VEC 1   // EL1h IRQ
    VEC 2   // EL1h FIQ
    VEC 3   // EL1h SError
    VEC 4   // EL0 sync
    VEC 5   // EL0 IRQ
    VEC 6   // EL0 FIQ
    VEC 7   // EL0 SError
    VEC 4
    VEC 5
    VEC 6
    VEC 7

zeton_vector_common:
    and     x30, x0, #3
    cmp     x30, #1                 // IRQ / FIQ：先忽略，返回
    b.eq    3f
    cmp     x30, #2
    b.eq    3f
    mrs     x1, esr_el1
    mrs     x2, elr_el1
    mrs     x3, far_el1
    bl      zeton_arch_exception     // [[noreturn]]
3:  ldp     x0, x30, [sp]
    add     sp, sp, #16
    eret

    .section .bss
    .balign 16
kernel_stack:
    .skip 64 * 1024
kernel_stack_top:
