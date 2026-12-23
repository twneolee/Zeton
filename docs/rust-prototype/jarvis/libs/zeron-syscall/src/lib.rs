#![no_std]
use core::arch::asm;

#[inline(always)]
pub unsafe fn sys_call3(id: usize, a0: usize, a1: usize, a2: usize) -> usize {
    #[cfg(target_arch = "x86_64")]
    {
        let ret: usize;
        asm!(
            "syscall",
            inlateout("rax") id => ret,
            in("rdi") a0,
            in("rsi") a1,
            in("rdx") a2,
            out("rcx") _,
            out("r11") _,
            options(nostack)
        );
        return ret;
    }

    #[cfg(target_arch = "aarch64")]
    {
        let ret: usize;
        asm!(
        "svc #0",
        in("x8") id,
        inlateout("x0") a0 => ret,
        in("x1") a1,
        in("x2") a2,
                    options(nostack)
                );
        return ret;
    }

    #[cfg(target_arch = "riscv64")]
    {
        let ret: usize;
        asm!(
                "ecall",
        in("a7") id,
        inlateout("a0") a0 => ret,
        in("a1") a1,
        in("a2") a2,
                    options(nostack)
                );
        return ret;
    }

    #[cfg(not(any(
        target_arch = "x86_64",
        target_arch = "aarch64",
        target_arch = "riscv64"
    )))]
    {
        let _ = (id, a0, a1, a2);
        0
    }
}
