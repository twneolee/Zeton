.section .rodata
.globl ap_trampoline_start
.globl ap_trampoline_end
.align 16
ap_trampoline_start:
.code16
    cli
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    lgdt (0x8000 + ap_gdt32_ptr - ap_trampoline_start)
    mov %cr0, %eax
    or $0x01, %eax
    mov %eax, %cr0
    ljmp $0x08, $(0x8000 + ap_pm32 - ap_trampoline_start)
.code32
ap_pm32:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4
    mov (0x8F00), %eax
    mov %eax, %cr3
    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr
    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0
    lgdt (0x8000 + ap_gdt64_ptr - ap_trampoline_start)
    ljmp $0x08, $(0x8000 + ap_lm64 - ap_trampoline_start)
.code64
ap_lm64:
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0xFEE00020, %rax
    mov (%rax), %ecx
    shr $24, %ecx
    shl $14, %rcx
    mov (0x8F08), %rsp
    add %rcx, %rsp
    mov (0x8F10), %rax
    call *%rax
1:  hlt
    jmp 1b
.align 8
ap_gdt32:
    .quad 0x0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
ap_gdt32_ptr:
    .word . - ap_gdt32 - 1
    .long (0x8000 + ap_gdt32 - ap_trampoline_start)
.align 8
ap_gdt64:
    .quad 0x0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
ap_gdt64_ptr:
    .word . - ap_gdt64 - 1
    .quad (0x8000 + ap_gdt64 - ap_trampoline_start)
ap_trampoline_end:
