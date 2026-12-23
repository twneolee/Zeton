use core::arch::asm;

/// ARM64 Generic Timer (EL1 Physical Timer, PPI IRQ 30) 週期性搶佔初始化
pub unsafe fn init_arm64_generic_timer() {
    let freq: u64;
    asm!("mrs {}, cntfrq_el0", out(reg) freq, options(nomem, nostack));
    // 設定每 10ms 觸發一次搶佔排程中斷 (freq / 100)
    let ticks = freq / 100;
    asm!(
        "msr cntp_tval_el0, {ticks}",
        "mov {ctl}, #1",             // ENABLE = 1, IMASK = 0
        "msr cntp_ctl_el0, {ctl}",
        "isb",
        ticks = in(reg) ticks,
        ctl = out(reg) _,
        options(nostack)
    );
}

#[inline(always)]
pub unsafe fn reload_arm64_timer() {
    let freq: u64;
    asm!("mrs {}, cntfrq_el0", out(reg) freq, options(nomem, nostack));
    asm!("msr cntp_tval_el0, {}", in(reg) freq / 100, options(nostack));
}
