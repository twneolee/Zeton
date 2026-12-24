// Zeton UEFI Loader — aarch64 交接
//
// UEFI 在 AArch64 上開著 MMU 與 cache（identity map）。kernel 的進入條件和 Linux arm64 一樣：
// MMU 關閉、D-cache 關閉，所以要先把 loader 寫過、kernel 會讀的記憶體寫回到 PoC，再關 MMU，然後跳過去。
//
// void zeton_loader_handoff(uint64_t entry /*x0*/, BootInfo* bi /*x1*/, const Range* ranges /*x2*/, uint32_t count /*w3*/)
// Range = { u64 base, u64 size }；跳進 kernel 時 x0 = BootInfo*，x1–x3 = 0
    .text
    .global zeton_loader_handoff
    .p2align 2
zeton_loader_handoff:
    msr     daifset, #0xf           // 遮罩所有中斷
    mov     x19, x0
    mov     x20, x1
    mov     w3, w3

    // D-cache 行大小：CTR_EL0.DminLine = log2(word 數)
    mrs     x9, ctr_el0
    ubfx    x9, x9, #16, #4
    mov     x10, #4
    lsl     x10, x10, x9
    sub     x11, x10, #1
1:  cbz     x3, 4f
    ldp     x4, x5, [x2], #16       // base, size
    add     x5, x4, x5
    bic     x4, x4, x11
2:  cmp     x4, x5
    b.hs    3f
    dc      civac, x4               // clean + invalidate 到 PoC
    add     x4, x4, x10
    b       2b
3:  sub     x3, x3, #1
    b       1b
4:  dsb     sy

    // 關掉目前 EL 的 MMU、D-cache、I-cache（identity map：關掉後 PC 一樣有效）
    mrs     x9, CurrentEL
    cmp     x9, #(2 << 2)
    b.eq    5f
    mrs     x9, sctlr_el1
    bic     x9, x9, #1              // M
    bic     x9, x9, #(1 << 2)       // C
    bic     x9, x9, #(1 << 12)      // I
    msr     sctlr_el1, x9
    isb
    b       6f
5:  mrs     x9, sctlr_el2
    bic     x9, x9, #1
    bic     x9, x9, #(1 << 2)
    bic     x9, x9, #(1 << 12)
    msr     sctlr_el2, x9
    isb
    // 從 EL2 進來時 kernel 會自己降到 EL1：先給 SCTLR_EL1 一個已知值（RES1 位元、MMU／cache 關）
    movz    x9, #0x0800
    movk    x9, #0x30d0, lsl #16
    msr     sctlr_el1, x9
6:  ic      iallu
    dsb     sy
    isb

    mov     x0, x20
    mov     x1, xzr
    mov     x2, xzr
    mov     x3, xzr
    br      x19

// uint64_t zeton_loader_clock_hz(EFI_BOOT_SERVICES*, …)
    .global zeton_loader_clock_hz
    .p2align 2
zeton_loader_clock_hz:
    mrs     x0, cntfrq_el0
    ret
