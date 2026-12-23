.section .multiboot2, "a"
.align 8
mb2_header_start:
    .long 0xE85250D6                # Multiboot2 Magic Number
    .long 0                         # Architecture: 0 (i386/x86 32-bit entry)
    .long mb2_header_end - mb2_header_start
    .long -(0xE85250D6 + 0 + (mb2_header_end - mb2_header_start))

    # End Tag
    .word 0
    .word 0
    .long 8
mb2_header_end:

.section .text
.code32
.globl _start
_start:
    cli                             # 1. 關閉中斷
    mov $boot_stack_top, %esp       # 2. 設定臨時堆疊
    mov %ebx, %edi                  # 3. 保存 Multiboot2 Info 指標至 EDI (64-bit 第一參數 RDI)

    # 4. 建立早期恆等映射頁表 (PML4 -> PDPT -> PD 映射前 1GB 記憶體，使用 2MB 大頁)
    mov $boot_pdpt, %eax
    or $0x03, %eax                  # Present + Writable
    mov %eax, boot_pml4

    mov $boot_pd, %eax
    or $0x03, %eax
    mov %eax, boot_pdpt

    mov $0, %ecx
.map_pd_loop:
    mov $0x200000, %eax             # 每頁 2MB
    mul %ecx
    or $0x83, %eax                  # Present + Writable + Page Size (2MB Huge Page)
    mov %eax, boot_pd(,%ecx,8)
    inc %ecx
    cmp $512, %ecx                  # 512 * 2MB = 1GB
    jne .map_pd_loop

    # 5. 開啟 PAE (CR4.PAE = 1) 並載入 PML4 頁表至 CR3
    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4

    mov $boot_pml4, %eax
    mov %eax, %cr3

    # 6. 設定 EFER.LME = 1 啟用 64-bit Long Mode
    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr

    # 7. 開啟分頁 (CR0.PG = 1)
    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0

    # 8. 載入 64-bit GDT 並長跳轉 (Far Jump) 進入 64-bit 程式碼段
    lgdt gdt64_ptr
    ljmp $0x08, $long_mode_entry

.code64
long_mode_entry:
    # 清零資料段暫存器
    mov $0, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    mov $boot_stack_top, %rsp
    call init_kernel                # 正式跳轉進入 Rust 64-bit 微核心！

halt64:
    hlt
    jmp halt64

.section .rodata
.align 8
gdt64:
    .quad 0x0000000000000000        # 0x00: Null Descriptor
    .quad 0x00AF9A000000FFFF        # 0x08: Kernel Code Segment (64-bit, Ring 0)
    .quad 0x00CF92000000FFFF        # 0x10: Kernel Data Segment (Ring 0)
    .quad 0x00CFFA000000FFFF        # 0x18: User Code Segment (64-bit, Ring 3)
    .quad 0x00CFF2000000FFFF        # 0x20: User Data Segment (Ring 3)
gdt64_ptr:
    .word . - gdt64 - 1
    .quad gdt64

.section .bss
.align 4096
boot_pml4:
    .space 4096
boot_pdpt:
    .space 4096
boot_pd:
    .space 4096
boot_stack_bottom:
    .space 4096 * 16                # 64KB 核心啟動堆疊
boot_stack_top:
