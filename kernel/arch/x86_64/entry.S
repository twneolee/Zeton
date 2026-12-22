// Zeton kernel entry (x86_64)
// 進入時：64 位元長模式、韌體的頁表（恆等對映）、rdi = BootInfo*（實體位址）；這段在實體位址執行，只能用 PC 相對定址
    .section .text.entry, "ax"
    .global _start
    .type _start, @function
_start:
    cli
    cld
    mov     %rdi, %rbx                      // BootInfo*
    lea     kernel_stack_top(%rip), %rsp
    xor     %ebp, %ebp
    lea     _start(%rip), %r12              // kernel 的實體起點（_start 在映像最前面）
    mov     %r12, %rsi
    movabs  $_start, %rdx                   // 執行位址
    call    zeton_early_map
    test    %rax, %rax
    jz      9f
    mov     %cr4, %rcx                      // 關 PGE：清掉韌體的 global TLB 項目
    and     $~0x80, %rcx
    mov     %rcx, %cr4
    mov     %rax, %cr3
    movabs  $1f, %rax
    jmp     *%rax
1:  movabs  $kernel_stack_top, %rsp         // ---- 從這裡起在高位址 ----
    lgdt    gdt_ptr(%rip)
    pushq   $0x08
    lea     2f(%rip), %rax
    pushq   %rax
    lretq
2:  mov     $0x10, %eax
    mov     %eax, %ds
    mov     %eax, %es
    mov     %eax, %ss
    xor     %eax, %eax
    mov     %eax, %fs
    mov     %eax, %gs
    mov     %rbx, %rdi
    mov     %r12, %rsi
    call    kmain                           // kmain(BootInfo* 實體位址, kernel 實體起點)
9:  hlt
    jmp     9b

    .text
// void zeton_arch_switch_root(uint64_t root_pa, uint64_t delta)
    .global zeton_arch_switch_root
zeton_arch_switch_root:
    mov     %cr4, %rcx                      // 暫時頁表的項目有 G 位元：關 PGE 再開才清得掉
    mov     %rcx, %rdx
    and     $~0x80, %rcx
    mov     %rcx, %cr4
    mov     %rdi, %cr3
    or      $0x80, %rdx
    mov     %rdx, %cr4
    ret

// ---- 例外：32 個入口，沒有錯誤碼的補 0；都走 IST1（自己的堆疊）----
.macro ISR n
    .balign 16
    .if (\n == 8) || (\n >= 10 && \n <= 14) || (\n == 17) || (\n == 21) || (\n == 29) || (\n == 30)
    .else
    pushq   $0
    .endif
    pushq   $\n
    jmp     isr_common
.endm
    .balign 16
    .global zeton_isr_table
zeton_isr_table:                            // 每個入口 16 bytes
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    ISR \n
    .endr
isr_common:                                 // 堆疊：向量、錯誤碼、RIP、CS、RFLAGS、RSP、SS
    cld
    pop     %rdi
    pop     %rsi
    pop     %rdx
    mov     %cr2, %rcx
    and     $~0xF, %rsp
    call    zeton_arch_exception            // [[noreturn]] (vector, error, rip, cr2)

    .data
    .balign 16
    .global zeton_gdt
zeton_gdt:
    .quad 0
    .quad 0x00AF9B000000FFFF                // 0x08 核心程式（L = 1）
    .quad 0x00CF93000000FFFF                // 0x10 核心資料
    .quad 0, 0                              // 0x18 TSS（cpu_init 填）
gdt_ptr:
    .word gdt_ptr - zeton_gdt - 1
    .quad zeton_gdt

    .section .bss.stack, "aw", @nobits
    .balign 4096
    .global kernel_stack_guard
kernel_stack_guard:                 // 正式頁表不對映這一頁：堆疊爆掉會故障
    .skip 4096
kernel_stack:
    .skip 64 * 1024
kernel_stack_top:
trap_stack:                         // 例外處理用自己的堆疊（核心堆疊爆掉時也印得出來）
    .skip 16 * 1024
    .global trap_stack_top
trap_stack_top:
