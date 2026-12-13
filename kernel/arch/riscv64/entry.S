// NovaOS kernel entry (riscv64)
// 進入時：a0 = BootInfo*（由開機程式／模擬器準備），Machine 或 Supervisor mode 皆可
    .section .text.entry, "ax"
    .global _start
    .type _start, @function
_start:
    .option push
    .option norelax
    la      gp, __global_pointer$
    .option pop
    la      sp, kernel_stack_top
    mv      s0, zero
    call    kmain           // a0 原封不動傳入
1:  wfi
    j       1b

    .section .bss
    .align 4
kernel_stack:
    .skip 64 * 1024
kernel_stack_top:
