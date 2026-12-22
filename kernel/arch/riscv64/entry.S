// Zeton kernel entry (riscv64)
// 進入時：a0 = BootInfo*（實體位址），S-mode、satp = 0、中斷關閉；在實體位址執行，只能用 PC 相對定址
    .section .text.entry, "ax"
    .global _start
    .type _start, @function
_start:
    csrw    sie, zero
    mv      s1, a0
    la      sp, kernel_stack_top
    la      s2, _start              // kernel 的實體起點
    mv      a1, s2
    ld      a2, virt_start          // 執行位址
    call    zeton_early_map
    beqz    a0, 9f
    srli    a0, a0, 12
    li      t0, 8                   // Sv39
    slli    t0, t0, 60
    or      a0, a0, t0
    ld      t1, virt_high
    sfence.vma
    csrw    satp, a0
    sfence.vma
    jr      t1
1:                                  // ---- 從這裡起在高位址 ----
    .option push
    .option norelax
    la      gp, __global_pointer$
    .option pop
    la      sp, kernel_stack_top
    la      t0, zeton_trap
    csrw    stvec, t0
    li      s0, 0
    mv      a0, s1
    mv      a1, s2
    call    kmain                   // kmain(BootInfo* 實體位址, kernel 實體起點)
9:  wfi
    j       9b
    .balign 8
virt_start: .quad _start
virt_high:  .quad 1b

    .text
// void zeton_arch_switch_root(uint64_t root_pa, uint64_t delta)
    .global zeton_arch_switch_root
zeton_arch_switch_root:
    srli    a0, a0, 12
    li      t0, 8
    slli    t0, t0, 60
    or      a0, a0, t0
    sfence.vma                      // 新頁表的寫入要先看得到
    csrw    satp, a0
    sfence.vma
    ret

// 例外：目前印出原因後停住（S2 再分）。換到自己的堆疊：核心堆疊爆掉時也印得出來
    .balign 4
zeton_trap:
    la      sp, trap_stack_top
    csrr    a0, scause
    csrr    a1, sepc
    csrr    a2, stval
    call    zeton_arch_exception    // [[noreturn]]

    .section .bss.stack, "aw", %nobits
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
