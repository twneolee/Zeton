use core::arch::asm;

/// RISC-V 64 OpenSBI Timer 擴充 (EID = 0x54494D45 "TIME", FID = 0) 設定下一次搶佔中斷
pub unsafe fn set_sbi_next_timer(delta_ticks: u64) {
    let cur_time: u64;
    asm!("csrr {}, time", out(reg) cur_time, options(nomem, nostack));
    let next_deadline = cur_time + delta_ticks;

    // 呼叫 OpenSBI set_timer(next_deadline) 並開啟 sie.STIE (bit 5)
    asm!(
        "ecall",
        in("a7") 0x5449_4D45usize,
        in("a6") 0usize,
        in("a0") next_deadline,
        lateout("a0") _,
        lateout("a1") _,
        options(nostack)
    );
    asm!("li t0, (1 << 5); csrs sie, t0", out("t0") _, options(nostack));
}
