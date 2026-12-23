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
    la      t0, trap_stack_top
    csrw    sscratch, t0            // 執行 kmod 時，sscratch 一直是例外處理用的堆疊頂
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

// 例外與中斷。sscratch 換出例外堆疊，再馬上放回去：處理途中又出例外時從頂端重新開始（一定停機，蓋掉沒關係）
    .balign 4
zeton_trap:                         // gp 留著使用者的值：核心用 -mno-relax 編譯，不靠它
    csrrw   sp, sscratch, sp        // sp = 目前執行緒 TCB 裡的 Context 尾端，sscratch = 原來的 sp
    sd      t0, 40-272(sp)
    csrrw   t0, sscratch, sp        // sscratch 換回去，拿到原來的 sp
    addi    sp, sp, -272
    sd      t0, 16(sp)
    sd      x1, 8(sp)
    sd      x3, 24(sp)
    sd      x4, 32(sp)
    sd      x6, 48(sp)
    sd      x7, 56(sp)
    sd      x8, 64(sp)
    sd      x9, 72(sp)
    sd      x10, 80(sp)
    sd      x11, 88(sp)
    sd      x12, 96(sp)
    sd      x13, 104(sp)
    sd      x14, 112(sp)
    sd      x15, 120(sp)
    sd      x16, 128(sp)
    sd      x17, 136(sp)
    sd      x18, 144(sp)
    sd      x19, 152(sp)
    sd      x20, 160(sp)
    sd      x21, 168(sp)
    sd      x22, 176(sp)
    sd      x23, 184(sp)
    sd      x24, 192(sp)
    sd      x25, 200(sp)
    sd      x26, 208(sp)
    sd      x27, 216(sp)
    sd      x28, 224(sp)
    sd      x29, 232(sp)
    sd      x30, 240(sp)
    sd      x31, 248(sp)
    csrr    t0, sepc
    sd      t0, 256(sp)
    csrr    t0, sstatus
    sd      t0, 264(sp)
    mv      a0, sp                  // arch::Context*
    csrr    a1, scause
    csrr    a2, stval
    la      sp, trap_work_top
    call    zeton_arch_trap         // 回傳要繼續的那條執行緒的 Context*
    mv      sp, a0
    addi    t0, sp, 272
    csrw    sscratch, t0            // 下次進核心直接存進它的 TCB
    ld      t0, 256(sp)
    csrw    sepc, t0
    ld      t0, 264(sp)
    csrw    sstatus, t0
    ld      x1, 8(sp)
    ld      x3, 24(sp)
    ld      x4, 32(sp)
    ld      x5, 40(sp)
    ld      x6, 48(sp)
    ld      x7, 56(sp)
    ld      x8, 64(sp)
    ld      x9, 72(sp)
    ld      x10, 80(sp)
    ld      x11, 88(sp)
    ld      x12, 96(sp)
    ld      x13, 104(sp)
    ld      x14, 112(sp)
    ld      x15, 120(sp)
    ld      x16, 128(sp)
    ld      x17, 136(sp)
    ld      x18, 144(sp)
    ld      x19, 152(sp)
    ld      x20, 160(sp)
    ld      x21, 168(sp)
    ld      x22, 176(sp)
    ld      x23, 184(sp)
    ld      x24, 192(sp)
    ld      x25, 200(sp)
    ld      x26, 208(sp)
    ld      x27, 216(sp)
    ld      x28, 224(sp)
    ld      x29, 232(sp)
    ld      x30, 240(sp)
    ld      x31, 248(sp)
    ld      sp, 16(sp)
    sret

// int zeton_guarded_call(void (*fn)(), JumpBuf*)
    .global zeton_guarded_call
zeton_guarded_call:
    sd      ra, 0(a1)
    sd      sp, 8(a1)
    sd      s0, 16(a1)
    sd      s1, 24(a1)
    sd      s2, 32(a1)
    sd      s3, 40(a1)
    sd      s4, 48(a1)
    sd      s5, 56(a1)
    sd      s6, 64(a1)
    sd      s7, 72(a1)
    sd      s8, 80(a1)
    sd      s9, 88(a1)
    sd      s10, 96(a1)
    sd      s11, 104(a1)
    addi    sp, sp, -16
    sd      ra, 0(sp)
    jalr    a0
    ld      ra, 0(sp)
    addi    sp, sp, 16
    li      a0, 0
    ret
// 故障後 sret 到這裡，a0 = JumpBuf*：當作 zeton_guarded_call 回傳 1
    .global zeton_guard_fail
zeton_guard_fail:
    ld      ra, 0(a0)
    ld      sp, 8(a0)
    ld      s0, 16(a0)
    ld      s1, 24(a0)
    ld      s2, 32(a0)
    ld      s3, 40(a0)
    ld      s4, 48(a0)
    ld      s5, 56(a0)
    ld      s6, 64(a0)
    ld      s7, 72(a0)
    ld      s8, 80(a0)
    ld      s9, 88(a0)
    ld      s10, 96(a0)
    ld      s11, 104(a0)
    li      a0, 1
    ret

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
