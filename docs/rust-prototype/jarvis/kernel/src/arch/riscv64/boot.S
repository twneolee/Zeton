.section .text.entry
.globl _start
_start:
    csrw sie, zero
    la sp, boot_stack_top
    call init_kernel
1:  wfi
    j 1b
.section .bss.stack
.align 12
.space 65536
boot_stack_top:
