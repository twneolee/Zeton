.section .multiboot2, "a"
.align 8
mb2_start:
    .long 0xE85250D6
    .long 0
    .long mb2_end - mb2_start
    .long -(0xE85250D6 + 0 + (mb2_end - mb2_start))
    .word 0
    .word 0
    .long 8
mb2_end:

.section .text
.code32
.globl _start
_start:
    cli
    mov $boot_stack_top, %esp
    mov %ebx, %edi
    mov $boot_pdpt, %eax
    or $0x03, %eax
    mov %eax, boot_pml4
    mov $boot_pd, %eax
    or $0x03, %eax
    mov %eax, boot_pdpt
    mov $0, %ecx
.Lmap:
    mov $0x200000, %eax
    mul %ecx
    or $0x83, %eax
    mov %eax, boot_pd(,%ecx,8)
    inc %ecx
    cmp $512, %ecx
    jne .Lmap

    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4
    mov $boot_pml4, %eax
    mov %eax, %cr3
    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr
    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0
    lgdt gdt64_ptr
    ljmp $0x08, $long_mode_entry

.code64
long_mode_entry:
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $boot_stack_top, %rsp
    call init_kernel
1:  hlt
    jmp 1b

.section .rodata
.align 8
gdt64:
    .quad 0x0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
    .quad 0x00CFF2000000FFFF
    .quad 0x00AFFA000000FFFF
gdt64_ptr:
    .word . - gdt64 - 1
    .quad gdt64

.section .bss
.align 4096
boot_pml4: .space 4096
boot_pdpt: .space 4096
boot_pd:   .space 4096
boot_stack_bottom: .space 65536
boot_stack_top:
