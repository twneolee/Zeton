// NovaOS kernel entry (x86_64)
// loader 以 SysV ABI 呼叫：rdi = BootInfo*
    .section .text.entry, "ax"
    .global _start
    .type _start, @function
_start:
    cli
    lea     kernel_stack_top(%rip), %rsp
    xor     %rbp, %rbp
    call    kmain           // rdi 原封不動傳入
1:  hlt
    jmp     1b

    .section .bss
    .align 16
kernel_stack:
    .skip 64 * 1024
kernel_stack_top:
