.section .text.boot
.globl _start
_start:
    mov x19, x0
    mrs x0, mpidr_el1
    and x0, x0, #0xFF
    cbnz x0, 2f
    msr daifset, #0xF
    ldr x0, =boot_stack_top
    mov sp, x0
    mov x0, x19
    bl init_kernel
2:  wfe
    b 2b
.section .bss.stack
.align 12
.space 65536
boot_stack_top:
