// Zeton kernel entry (aarch64)
// 進入時：x0 = BootInfo*（實體位址），EL1 或 EL2、MMU 與 cache 關閉、中斷遮罩；在實體位址執行，只能用 PC 相對定址
    .section .text.entry, "ax"
    .global _start
    .type _start, @function
_start:
    mov     x19, x0                 // 保存 BootInfo*
    mrs     x1, CurrentEL
    lsr     x1, x1, #2
    cmp     x1, #2
    b.ne    1f
    // EL2 → EL1（QEMU -machine virtualization=on、實體開發板的 UEFI）：EL1 為 AArch64、不攔截計時器，ERET 到 1:
    mov     x1, #(1 << 31)          // HCR_EL2.RW
    msr     hcr_el2, x1
    mov     x1, #3
    msr     cnthctl_el2, x1
    msr     cntvoff_el2, xzr
    mrs     x1, id_aa64pfr0_el1     // 有 GICv3 的系統暫存器介面：讓 EL1 能用
    ubfx    x1, x1, #24, #4
    cbz     x1, 5f
    mrs     x1, S3_4_C12_C9_5       // ICC_SRE_EL2：SRE、Enable
    orr     x1, x1, #1
    orr     x1, x1, #8
    msr     S3_4_C12_C9_5, x1
    isb
    msr     S3_4_C12_C11_0, xzr     // ICH_HCR_EL2
5:
    mov     x1, #0x3c5              // EL1h，DAIF 全遮罩
    msr     spsr_el2, x1
    adr     x1, 1f
    msr     elr_el2, x1
    eret
1:  msr     daifset, #0xf
    adrp    x1, kernel_stack_top
    add     x1, x1, :lo12:kernel_stack_top
    mov     sp, x1
    adrp    x20, _start             // kernel 的實體起點（映像 2 MiB 對齊）
    mov     x0, x19
    mov     x1, x20
    ldr     x2, =_start             // 執行位址
    bl      zeton_early_map
    cbz     x0, 9f

    // 頁表、堆疊是在 cache 關著的時候寫的，直接進了記憶體；cache 裡可能還有同一段位址的舊資料（loader 寫回後留下乾淨的行）。
    // 開 cache 以前全部作廢，不然頁表走訪會讀到舊的 0。
    // ★ 模擬器和 QEMU TCG 沒有真的 cache：這一段漏了、寫錯了都測不出來，改動要靠審查。
    mrs     x9, ctr_el0
    ubfx    x9, x9, #16, #4
    mov     x10, #4
    lsl     x10, x10, x9            // D-cache 行大小
    adrp    x11, __bss_start        // 頁對齊
    adrp    x12, __kernel_end
    add     x12, x12, :lo12:__kernel_end
2:  dc      ivac, x11
    add     x11, x11, x10
    cmp     x11, x12
    b.lo    2b
    dsb     sy

    ldr     x1, =ZETON_MAIR
    msr     mair_el1, x1
    ldr     x1, =ZETON_TCR
    mrs     x2, id_aa64mmfr0_el1
    and     x2, x2, #0xf            // PARange；IPS 最多填 48 位元（5）
    mov     x3, #5
    cmp     x2, x3
    csel    x2, x2, x3, lo
    orr     x1, x1, x2, lsl #32
    msr     tcr_el1, x1
    msr     ttbr0_el1, x0           // 暫時頁表：恆等對映（低半部）和高位址在同一張根頁表
    msr     ttbr1_el1, x0
    isb
    tlbi    vmalle1
    ic      iallu
    dsb     nsh
    isb
    ldr     x1, =ZETON_SCTLR
    msr     sctlr_el1, x1
    isb
    ldr     x1, =3f
    br      x1
3:  ldr     x1, =trap_stack_top     // ---- 從這裡起在高位址 ----
    mov     sp, x1                  // SP_EL1：只給例外處理
    msr     spsel, #0               // 之後的 sp 是 SP_EL0
    ldr     x1, =kernel_stack_top
    mov     sp, x1
    ldr     x1, =zeton_vectors
    msr     vbar_el1, x1
    isb
    mov     x29, xzr
    mov     x30, xzr
    mov     x0, x19
    mov     x1, x20
    bl      kmain                   // kmain(BootInfo* 實體位址, kernel 實體起點)
9:  wfi
    b       9b

// T0SZ = T1SZ = 16（48 位元）、走訪用 WB＋inner shareable、TG0 = TG1 = 4K
.set ZETON_TCR, (16) | (1 << 8) | (1 << 10) | (3 << 12) | (16 << 16) | (1 << 24) | (1 << 26) | (3 << 28) | (2 << 30)
.set ZETON_MAIR, 0x4404FF            // 和 arch_pte.h 的 kMair 相同
.set ZETON_SCTLR, 0x30d00800 | (1 << 0) | (1 << 2) | (1 << 12)  // RES1、M、C、I
    .ltorg

    .text
// void zeton_arch_switch_root(uint64_t root_pa, uint64_t delta)
// 新舊頁表對同一段位址的頁大小不同（2 MiB → 4 KiB），架構規定中間要先變成沒有對映（break-before-make）。
// 所以先跳到恆等對映（TTBR0）的自己，把 TTBR1 換成空的、清 TLB，再換成新的。delta = 執行位址 − 實體位址
    .global zeton_arch_switch_root
    .balign 64
zeton_arch_switch_root:
    adr     x2, 1f
    sub     x2, x2, x1
    adrp    x3, zeton_empty_table
    sub     x3, x3, x1
    br      x2
1:  msr     ttbr1_el1, x3
    isb
    tlbi    vmalle1
    dsb     nsh
    isb
    dsb     ishst                   // 新頁表的寫入要先看得到
    msr     ttbr1_el1, x0
    isb
    ret                             // x30 是高位址
// 拿掉低半部的恆等對映
    .global zeton_arch_drop_low
zeton_arch_drop_low:
    adrp    x3, zeton_empty_table
    sub     x3, x3, x0
    msr     ttbr0_el1, x3
    isb
    tlbi    vmalle1
    dsb     nsh
    isb
    ret

// ---- 例外向量表（2 KB 對齊，16 個入口各 0x80 bytes）----
// kmod 用 SP_EL0 執行，例外自動換到 SP_EL1：它指著目前執行緒 TCB 裡的 Context 尾端。kind：0 同步、1 IRQ、2 FIQ、3 SError；
// +4 = 處理例外的途中又出例外（用 SP_EL1 時）；+8 = 從使用者模式來
.macro VEC kind
    .balign 0x80
    .if (\kind & 4)
    ldr     x0, =trap_stack_top     // 這種情況一定停機，只要堆疊能用
    mov     sp, x0
    .endif
    sub     sp, sp, #272
    stp     x0, x1, [sp]
    mov     x1, #\kind
    b       zeton_vector_common
.endm
    .balign 0x800
    .global zeton_vectors
zeton_vectors:
    .irp k, 0,1,2,3, 4,5,6,7, 8,9,10,11, 8,9,10,11
    VEC \k
    .endr
zeton_vector_common:
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x16, x17, [sp, #128]
    stp     x18, x19, [sp, #144]
    stp     x20, x21, [sp, #160]
    stp     x22, x23, [sp, #176]
    stp     x24, x25, [sp, #192]
    stp     x26, x27, [sp, #208]
    stp     x28, x29, [sp, #224]
    mrs     x2, sp_el0
    stp     x30, x2, [sp, #240]
    mrs     x2, elr_el1
    mrs     x3, spsr_el1
    stp     x2, x3, [sp, #256]
    mov     x0, sp                  // arch::Context*
    mrs     x2, esr_el1
    mrs     x3, far_el1
    ldr     x4, =trap_work_top
    mov     sp, x4
    bl      zeton_arch_trap         // (Context*, kind, esr, far) → 要繼續的那條執行緒的 Context*
    mov     sp, x0                  // 還原完加回去，SP_EL1 就停在它的 Context 尾端：下次進核心直接存進 TCB
    ldp     x2, x3, [sp, #256]
    msr     elr_el1, x2
    msr     spsr_el1, x3
    ldp     x30, x2, [sp, #240]
    msr     sp_el0, x2
    ldp     x28, x29, [sp, #224]
    ldp     x26, x27, [sp, #208]
    ldp     x24, x25, [sp, #192]
    ldp     x22, x23, [sp, #176]
    ldp     x20, x21, [sp, #160]
    ldp     x18, x19, [sp, #144]
    ldp     x16, x17, [sp, #128]
    ldp     x14, x15, [sp, #112]
    ldp     x12, x13, [sp, #96]
    ldp     x10, x11, [sp, #80]
    ldp     x8, x9, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp]
    add     sp, sp, #272
    eret
    .ltorg

// void zeton_set_trap_frame(Context*)：第一次設定 SP_EL1（用 SP_EL0 執行時）
    .global zeton_set_trap_frame
zeton_set_trap_frame:
    add     x0, x0, #272
    msr     spsel, #1
    mov     sp, x0
    msr     spsel, #0
    ret

// int zeton_guarded_call(void (*fn)(), JumpBuf*)
    .global zeton_guarded_call
zeton_guarded_call:
    stp     x19, x20, [x1]
    stp     x21, x22, [x1, #16]
    stp     x23, x24, [x1, #32]
    stp     x25, x26, [x1, #48]
    stp     x27, x28, [x1, #64]
    stp     x29, x30, [x1, #80]
    mov     x2, sp
    str     x2, [x1, #96]
    stp     x29, x30, [sp, #-16]!
    blr     x0
    ldp     x29, x30, [sp], #16
    mov     w0, #0
    ret
// 故障後 eret 到這裡，x0 = JumpBuf*：當作 zeton_guarded_call 回傳 1
    .global zeton_guard_fail
zeton_guard_fail:
    ldp     x19, x20, [x0]
    ldp     x21, x22, [x0, #16]
    ldp     x23, x24, [x0, #32]
    ldp     x25, x26, [x0, #48]
    ldp     x27, x28, [x0, #64]
    ldp     x29, x30, [x0, #80]
    ldr     x2, [x0, #96]
    mov     sp, x2
    mov     w0, #1
    ret

    .section .bss.tables, "aw", %nobits
    .balign 4096
    .global zeton_empty_table
zeton_empty_table:
    .skip 4096

    .section .bss.stack, "aw", %nobits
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
