from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART5 = {
    # 1. 更新 boot.S 的 GDT 順序，100% 對齊 sysretq 硬體選擇子公式：
    #    0x08: Kernel Code | 0x10: Kernel Data | 0x18: User Data (SS=0x1B) | 0x20: User Code (CS=0x23)
    "kernel/src/arch/x86_64/boot.S": r'''.section .multiboot2, "a"
.align 8
mb2_start:
    .long 0xE85250D6
    .long 0
    .long mb2_end - mb2_start
    .long -(0xE85250D6 + 0 + (mb2_end - mb2_start))
    .word 0
    .word 0
    .long 8
mb2_end:

.section .text
.code32
.globl _start
_start:
    cli
    mov $boot_stack_top, %esp
    mov %ebx, %edi

    # 建立早期恆等映射頁表 (加上 U=1 權限位元 0x07，方便 PoC 直接執行 Ring 3 跳轉)
    mov $boot_pdpt, %eax
    or $0x07, %eax                  # Present + Writable + User
    mov %eax, boot_pml4

    mov $boot_pd, %eax
    or $0x07, %eax
    mov %eax, boot_pdpt

    mov $0, %ecx
.Lmap:
    mov $0x200000, %eax
    mul %ecx
    or $0x87, %eax                  # Present + Writable + User + 2MB Page
    mov %eax, boot_pd(,%ecx,8)
    inc %ecx
    cmp $512, %ecx
    jne .Lmap

    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4

    mov $boot_pml4, %eax
    mov %eax, %cr3

    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr

    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0

    lgdt gdt64_ptr
    ljmp $0x08, $long_mode_entry

.code64
long_mode_entry:
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $boot_stack_top, %rsp
    call init_kernel
1:  hlt
    jmp 1b

.section .rodata
.align 8
gdt64:
    .quad 0x0000000000000000        # 0x00: Null
    .quad 0x00AF9A000000FFFF        # 0x08: Kernel Code (Ring 0)
    .quad 0x00CF92000000FFFF        # 0x10: Kernel Data (Ring 0)
    .quad 0x00CFF2000000FFFF        # 0x18: User Data   (Ring 3 -> SS = 0x1B)
    .quad 0x00AFFA000000FFFF        # 0x20: User Code   (Ring 3 -> CS = 0x23)
gdt64_ptr:
    .word . - gdt64 - 1
    .quad gdt64

.section .bss
.align 4096
boot_pml4: .space 4096
boot_pdpt: .space 4096
boot_pd:   .space 4096
boot_stack_bottom: .space 65536
boot_stack_top:
''',

    # 2. 完整實作 syscall/sysret MSR 初始化與 Ring 3 降級跳轉 (iretq)
    "kernel/src/arch/x86_64/syscall.rs": r'''use core::arch::{asm, global_asm};
use crate::kprintln;

const IA32_EFER: u32 = 0xC000_0080;
const IA32_STAR: u32 = 0xC000_0081;
const IA32_LSTAR: u32 = 0xC000_0082;
const IA32_FMASK: u32 = 0xC000_0084;

#[inline]
unsafe fn rdmsr(msr: u32) -> u64 {
    let (lo, hi): (u32, u32);
    asm!("rdmsr", in("ecx") msr, out("eax") lo, out("edx") hi, options(nomem, nostack));
    ((hi as u64) << 32) | (lo as u64)
}

#[inline]
unsafe fn wrmsr(msr: u32, val: u64) {
    asm!("wrmsr", in("ecx") msr, in("eax") val as u32, in("edx") (val >> 32) as u32, options(nomem, nostack));
}

#[no_mangle]
static mut KERNEL_SYSCALL_RSP: usize = 0;
#[no_mangle]
static mut USER_SAVED_RSP: usize = 0;

pub unsafe fn init_syscall(kernel_rsp: usize) {
    KERNEL_SYSCALL_RSP = kernel_rsp;
    let efer = rdmsr(IA32_EFER);
    wrmsr(IA32_EFER, efer | 1); // EFER.SCE = 1
    // STAR[47:32] = 0x0008 (Kernel CS), STAR[63:48] = 0x0010 (User SS=0x1B, User CS=0x23)
    wrmsr(IA32_STAR, (0x0010u64 << 48) | (0x0008u64 << 32));
    wrmsr(IA32_LSTAR, syscall_entry as usize as u64);
    wrmsr(IA32_FMASK, 1 << 9); // 進入核心時遮蔽 IF
}

extern "C" {
    fn syscall_entry();
}

global_asm!(r#"
.section .text
.globl syscall_entry
syscall_entry:
    mov [rip + USER_SAVED_RSP], rsp
    mov rsp, [rip + KERNEL_SYSCALL_RSP]

    push [rip + USER_SAVED_RSP]
    push r11
    push rcx
    push rdi
    push rsi
    push rdx

    # 呼叫 Rust 處理器: rust_on_syscall(syscall_id=rax, arg0=rdi, arg1=rsi, arg2=rdx)
    mov rcx, rdx
    mov rdx, rsi
    mov rsi, rdi
    mov rdi, rax
    call rust_on_syscall

    pop rdx
    pop rsi
    pop rdi
    pop rcx
    pop r11
    pop rsp
    sysretq
"#);

#[no_mangle]
extern "C" fn rust_on_syscall(id: usize, arg0: usize, arg1: usize, arg2: usize) -> usize {
    match id {
        0 => {
            // Fastpath IPC 狀態回報：z-init 從 Ring 3 傳來 SCXML 狀態編號！
            kprintln!(
                "[Kernel Fastpath IPC] 收到 Ring 3 (z-init) 系統呼叫！ServiceID={}, SCXML_State={}, Progress={}%",
                arg0, arg1, arg2
            );
            0
        }
        _ => usize::MAX,
    }
}

/// 執行特權降級 (Ring 0 -> Ring 3)，正式啟動第一隻 User Space Process (z-init)！
pub unsafe fn enter_ring3_process(entry_addr: usize, user_stack_top: usize, boot_arg: usize) -> ! {
    asm!(
        "cli",
        "mov ax, 0x1B",            // User Data Segment (0x18 | RPL 3)
        "mov ds, ax",
        "mov es, ax",
        "mov fs, ax",
        "mov gs, ax",
        "push 0x1B",               // SS
        "push {stack}",            // RSP
        "push 0x202",              // RFLAGS (IF=1)
        "push 0x23",               // CS (User Code Segment 0x20 | RPL 3)
        "push {entry}",            // RIP (z-init 進入點)
        "mov rdi, {arg}",          // 第一參數 RDI
        "iretq",
        stack = in(reg) user_stack_top,
        entry = in(reg) entry_addr,
        arg = in(reg) boot_arg,
        options(noreturn)
    );
}
''',

    "kernel/src/arch/x86_64/mod.rs": "pub mod syscall;\npub mod uart;\npub mod vga;\n",

    # 3. 更新 kernel/src/main.rs：內嵌第一隻 Ring 3 服務 z-init 並執行真實跳轉！
    "kernel/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::{asm, global_asm};
use core::panic::PanicInfo;
use core::ptr::write_bytes;

pub mod arch;

#[cfg(target_arch = "x86_64")]
global_asm!(include_str!("arch/x86_64/boot.S"));

#[cfg(target_arch = "aarch64")]
global_asm!(include_str!("arch/aarch64/boot.S"));

#[cfg(target_arch = "riscv64")]
global_asm!(include_str!("arch/riscv64/boot.S"));

#[macro_export]
macro_rules! kprint {
    ($($arg:tt)*) => ({
        use core::fmt::Write;
        #[cfg(target_arch = "x86_64")]
        let _ = write!($crate::arch::x86_64::uart::EarlyCom1, $($arg)*);
        #[cfg(target_arch = "aarch64")]
        let _ = write!($crate::arch::aarch64::uart::EarlyPl011, $($arg)*);
        #[cfg(target_arch = "riscv64")]
        let _ = write!($crate::arch::riscv64::uart::EarlyUart, $($arg)*);
    });
}

#[macro_export]
macro_rules! kprintln {
    () => ($crate::kprint!("\n"));
    ($($arg:tt)*) => ($crate::kprint!("{}\n", format_args!($($arg)*)));
}

unsafe fn clear_bss() {
    extern "C" {
        static mut sbss: u8;
        static mut ebss: u8;
    }
    let start = &raw mut sbss as usize;
    let end = &raw mut ebss as usize;
    if end > start {
        write_bytes(start as *mut u8, 0, end - start);
    }
}

/// 內嵌的首隻 User Space Process (z-init) 入口函式（將被微核心降級在 Ring 3 執行！）
#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn embedded_zinit_ring3_main(boot_magic: usize) -> ! {
    // 此刻 CPU 已處於 Ring 3 (User Mode)！
    // 模擬 z-init 的 SCXML 狀態機依序推進並透過 `syscall` 向微核心回報狀態：
    // State 0: ParseBootInfo (25%) -> State 1: SpawnDebugd (50%) -> State 6: SupervisorLoop (100%)
    let states: [(usize, usize); 3] = [(0, 25), (1, 50), (6, 100)];
    for (state_id, progress) in states {
        unsafe {
            asm!(
                "syscall",
                in("rax") 0usize,          // Syscall ID 0 = Fastpath IpcSend
                in("rdi") 1usize,          // Service ID 1 = z-init
                in("rsi") state_id,        // 當前 SCXML State ID
                in("rdx") progress,        // 開機進度百分比
                in("r10") boot_magic,
                out("rcx") _,
                out("r11") _,
                options(nostack)
            );
        }
    }

    // 進入穩態被動監控迴圈（注意：在 Ring 3 不可執行特權指令 hlt，只能執行 pause）
    loop {
        unsafe { asm!("pause"); }
    }
}

#[cfg(target_arch = "x86_64")]
static mut RING3_ZINIT_STACK: [u8; 16384] = [0; 16384];
#[cfg(target_arch = "x86_64")]
static mut KERNEL_SYSCALL_STACK_BUF: [u8; 16384] = [0; 16384];

fn kernel_common_main(arch_name: &str, arg0: usize) -> ! {
    #[cfg(target_arch = "x86_64")]
    unsafe {
        arch::x86_64::uart::EarlyCom1::init();
        let k_rsp = (&raw const KERNEL_SYSCALL_STACK_BUF as usize) + 16384;
        arch::x86_64::syscall::init_syscall(k_rsp);

        let mut vga = arch::x86_64::vga::VgaText::new(0x0A);
        vga.clear();
        vga.write_str("ZeroN OS v0.1.0 (x86_64 Long Mode)\n");
        vga.write_str("Dropping to Ring 3 -> Launching Process #1 (z-init)...\n");
    }

    kprintln!("==========================================================");
    kprintln!("  ZeroN OS — Pure 64-bit AI-Native Microkernel (v0.1.0)");
    kprintln!("==========================================================");
    kprintln!("[Arch] Target ISA : {}", arch_name);
    kprintln!("[Boot] Boot Arg0  : {:#x}", arg0);

    #[cfg(target_arch = "x86_64")]
    unsafe {
        let u_rsp = (&raw const RING3_ZINIT_STACK as usize) + 16384;
        let u_entry = embedded_zinit_ring3_main as usize;
        kprintln!("[Handoff] 執行 iretq 降級進入 Ring 3，啟動 Process #1 (z-init)...");
        arch::x86_64::syscall::enter_ring3_process(u_entry, u_rsp, 0x5A45_524F);
    }

    #[cfg(not(target_arch = "x86_64"))]
    loop {
        unsafe {
            #[cfg(target_arch = "aarch64")] asm!("wfe");
            #[cfg(target_arch = "riscv64")] asm!("wfi");
        }
    }
}

#[cfg(target_arch = "x86_64")]
#[no_mangle]
pub extern "C" fn init_kernel(mb2_info: usize) -> ! {
    unsafe { clear_bss(); }
    kernel_common_main("x86_64 (Long Mode)", mb2_info);
}

#[cfg(target_arch = "aarch64")]
#[no_mangle]
pub extern "C" fn init_kernel(dtb_addr: usize) -> ! {
    unsafe { clear_bss(); }
    kernel_common_main("ARM64 / AArch64 (EL1)", dtb_addr);
}

#[cfg(target_arch = "riscv64")]
#[no_mangle]
pub extern "C" fn init_kernel(hart_id: usize, _dtb: usize) -> ! {
    unsafe { clear_bss(); }
    kernel_common_main("RISC-V 64 / RV64GC (S-Mode)", hart_id);
}

#[panic_handler]
fn panic(info: &PanicInfo) -> ! {
    kprintln!("[KERNEL PANIC] {}", info);
    loop {}
}
''',
}

def main():
    for rel, content in FILES_PART5.items():
