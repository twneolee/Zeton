// Zeton UEFI Loader — riscv64 交接
//
// UEFI 在 S-mode 執行（下面是 OpenSBI），可能開著分頁（identity map）。kernel 的進入條件和 Linux RISC-V 一樣：
// satp = 0（不分頁）、S-mode 中斷關閉；kernel 位址是實體位址。
//
// void zeton_loader_handoff(uint64_t entry /*a0*/, BootInfo* bi /*a1*/, const Range* /*a2*/, uint32_t /*a3*/)
// 跳進 kernel 時 a0 = BootInfo*，a1 = 0
    .text
    .global zeton_loader_handoff
    .p2align 2
zeton_loader_handoff:
    csrci   sstatus, 2              // SIE = 0
    csrw    sie, zero
    mv      t0, a0
    mv      a0, a1
    li      a1, 0
    csrr    t1, satp
    beqz    t1, 1f                  // 本來就沒分頁：不用 sfence（只有 M-mode 的機器沒有 sfence.vma）
    csrw    satp, zero
    sfence.vma
1:  fence.i                         // kernel 程式是剛寫進記憶體的
    jr      t0

// uint64_t zeton_loader_clock_hz(EFI_BOOT_SERVICES*, …)：S-mode 讀不到頻率，由 ACPI RHCT／DTB 提供
    .global zeton_loader_clock_hz
    .p2align 2
zeton_loader_clock_hz:
    li      a0, 0
    ret
