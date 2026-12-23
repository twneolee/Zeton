#![no_std]

#[cfg(target_arch = "x86_64")]
pub mod x86_64;

#[cfg(target_arch = "aarch64")]
pub mod aarch64;

#[cfg(target_arch = "riscv64")]
pub mod riscv64;

/// 跨三架構統一的早期硬體初始化（中斷向量、系統呼叫通道、早期序列埠）
pub unsafe fn early_hardware_init(kernel_stack_top: usize) {
    #[cfg(target_arch = "x86_64")]
    {
        x86_64::uart::EarlyCom1::init();
        x86_64::idt::init_idt();
        x86_64::syscall::init_syscall_msr(kernel_stack_top);
    }

    #[cfg(target_arch = "aarch64")]
    {
        let _ = kernel_stack_top;
        aarch64::exception::init_exceptions();
    }

    #[cfg(target_arch = "riscv64")]
    {
        let _ = kernel_stack_top;
        riscv64::trap::init_traps();
    }
}

/// 跨三架構統一的首次降級跳轉 User Space（啟動 z-init Root Task）
pub unsafe fn jump_to_user_space(
    user_entry_va: usize,
    user_stack_va: usize,
    boot_info_va: usize,
) -> ! {
    #[cfg(target_arch = "x86_64")]
    x86_64::syscall::enter_user_space_x86(user_entry_va, user_stack_va, boot_info_va);

    #[cfg(target_arch = "aarch64")]
    aarch64::exception::enter_user_space_aarch64(user_entry_va, user_stack_va, boot_info_va);

    #[cfg(target_arch = "riscv64")]
    riscv64::mmu::enter_user_space(user_entry_va, user_stack_va, boot_info_va);
}
