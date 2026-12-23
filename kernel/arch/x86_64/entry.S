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
    mov     %cr4, %rcx                      // 關 PGE：清掉韌體的 global TLB 項目；PCIDE 也關，cpu_init 再開
    and     $~0x20080, %rcx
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

// ---- 例外與中斷：256 個入口，沒有錯誤碼的補 0；都走 IST（自己的堆疊）----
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
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127,128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,144,145,146,147,148,149,150,151,152,153,154,155,156,157,158,159,160,161,162,163,164,165,166,167,168,169,170,171,172,173,174,175,176,177,178,179,180,181,182,183,184,185,186,187,188,189,190,191,192,193,194,195,196,197,198,199,200,201,202,203,204,205,206,207,208,209,210,211,212,213,214,215,216,217,218,219,220,221,222,223,224,225,226,227,228,229,230,231,232,233,234,235,236,237,238,239,240,241,242,243,244,245,246,247,248,249,250,251,252,253,254,255
    ISR \n
    .endr
    .balign 16
isr_common:                                 // 已經在堆疊上：向量、錯誤碼、RIP、CS、RFLAGS、RSP、SS
    push    %rax
    push    %rbx
    push    %rcx
    push    %rdx
    push    %rsi
    push    %rdi
    push    %rbp
    push    %r8
    push    %r9
    push    %r10
    push    %r11
    push    %r12
    push    %r13
    push    %r14
    push    %r15
    pushq   $2                              // 清掉使用者可能設了的 DF、AC（AC 會讓 SMAP 失效）、NT
    popfq
    mov     %rsp, %rdi                      // arch::Context*：就在目前執行緒的 TCB 裡
    lea     trap_work_top(%rip), %rsp
    call    zeton_arch_trap                 // 回傳要繼續的那條執行緒的 Context*
    mov     %rax, %rsp
    add     $176, %rax
    mov     %rax, zeton_tss+36(%rip)        // IST1：下次進核心直接存進它的 TCB（SYSCALL 也用這個值）
    pop     %r15
    pop     %r14
    pop     %r13
    pop     %r12
    pop     %r11
    pop     %r10
    pop     %r9
    pop     %r8
    pop     %rbp
    pop     %rdi
    pop     %rsi
    pop     %rdx
    pop     %rcx
    pop     %rbx
    pop     %rax
    add     $16, %rsp
    iretq

// SYSCALL 進來：rcx = 返回位址、r11 = RFLAGS，堆疊還是使用者的。排成和中斷一樣的 Context（向量 256），走同一條路回去。
// 只有一顆 CPU，暫存 rsp 用一個固定的位置就好；多核時改成每顆 CPU 一份（swapgs）
    .global zeton_syscall_entry
    .balign 16
zeton_syscall_entry:
    mov     %rsp, user_rsp(%rip)
    mov     zeton_tss+36(%rip), %rsp
    pushq   $0x2B
    pushq   user_rsp(%rip)
    push    %r11
    pushq   $0x33
    push    %rcx
    pushq   $0
    pushq   $256
    jmp     isr_common

// int zeton_guarded_call(void (*fn)(), JumpBuf*)
    .global zeton_guarded_call
zeton_guarded_call:
    mov     %rbx, 0(%rsi)
    mov     %rbp, 8(%rsi)
    mov     %r12, 16(%rsi)
    mov     %r13, 24(%rsi)
    mov     %r14, 32(%rsi)
    mov     %r15, 40(%rsi)
    mov     %rsp, 48(%rsi)
    sub     $8, %rsp
    call    *%rdi
    add     $8, %rsp
    xor     %eax, %eax
    ret
// 故障後 iretq 到這裡，rdi = JumpBuf*：當作 zeton_guarded_call 回傳 1
    .global zeton_guard_fail
zeton_guard_fail:
    mov     0(%rdi), %rbx
    mov     8(%rdi), %rbp
    mov     16(%rdi), %r12
    mov     24(%rdi), %r13
    mov     32(%rdi), %r14
    mov     40(%rdi), %r15
    mov     48(%rdi), %rsp
    mov     $1, %eax
    ret

    .data
    .balign 16
user_rsp:
    .quad 0, 0
    .global zeton_gdt
zeton_gdt:
    .quad 0
    .quad 0x00AF9B000000FFFF                // 0x08 核心程式（L = 1）
    .quad 0x00CF93000000FFFF                // 0x10 核心資料
    .quad 0, 0                              // 0x18 TSS（cpu_init 填）
    .quad 0x00CFF3000000FFFF                // 0x28 使用者資料（SYSRET 規定資料在程式前面）
    .quad 0x00AFFB000000FFFF                // 0x30 使用者程式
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
    .skip 16 * 1024 - 512
    .global trap_work_top
trap_work_top:                      // 處理例外、系統呼叫的堆疊從這裡往下。上面那 512 bytes 放「沒有執行緒可以存」時的暫存器：
    .skip 512                       // 剛開機、處理途中又出例外（ARM）
    .global trap_stack_top
trap_stack_top:
    .skip 8 * 1024                          // NMI、#DF、#MC：可能打斷正在處理的例外，再給一個堆疊
    .global nmi_stack_top
nmi_stack_top:
