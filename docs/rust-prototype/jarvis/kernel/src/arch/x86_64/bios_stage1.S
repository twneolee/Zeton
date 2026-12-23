.code16
.section .text
.globl _bios_start

_bios_start:
    cli
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x7C00, %sp
    sti
    mov %dl, (boot_drive)

    # 讀取後續磁區至 0x10000 (64 sectors = 32KB)
    mov $dap_packet, %si
    mov $0x42, %ah
    mov (boot_drive), %dl
    int $0x13
    jc disk_error

    # 開啟 Fast A20
    in $0x92, %al
    or $0x02, %al
    out %al, $0x92

    # 進入 32-bit 保護模式
    cli
    lgdt gdt32_ptr
    mov %cr0, %eax
    or $0x01, %eax
    mov %eax, %cr0
    ljmp $0x08, $protected_mode_32

disk_error:
    hlt
    jmp disk_error

.code32
protected_mode_32:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x90000, %esp

    # 建立 identity paging (前 1GB 2MB 大頁)
    mov $bios_pml4, %eax
    mov $bios_pdpt, %ebx
    or $0x03, %ebx
    mov %ebx, (%eax)

    mov $bios_pdpt, %eax
    mov $bios_pd, %ebx
    or $0x03, %ebx
    mov %ebx, (%eax)

    xor %ecx, %ecx
.Lmap_bios:
    mov $0x200000, %eax
    mul %ecx
    or $0x83, %eax
    mov %eax, bios_pd(,%ecx,8)
    inc %ecx
    cmp $512, %ecx
    jne .Lmap_bios

    # 啟用 PAE + Long Mode (EFER.LME) + Paging
    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4

    mov $bios_pml4, %eax
    mov %eax, %cr3

    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr

    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0

    lgdt gdt64_bios_ptr
    ljmp $0x08, $bios_long_mode_entry

.code64
bios_long_mode_entry:
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x90000, %rsp
    mov $0x10000, %rax
    jmp *%rax

boot_drive: .byte 0
.align 4
dap_packet:
    .byte 0x10
    .byte 0
    .word 64
    .word 0x0000
    .word 0x1000
    .quad 1

.align 8
gdt32:
    .quad 0x0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
gdt32_ptr:
    .word . - gdt32 - 1
    .quad gdt32

.align 8
gdt64_bios:
    .quad 0x0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
gdt64_bios_ptr:
    .word . - gdt64_bios - 1
    .quad gdt64_bios

.align 4096
bios_pml4: .space 4096
bios_pdpt: .space 4096
bios_pd:   .space 4096

.org 510
.word 0xAA55
