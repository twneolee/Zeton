from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-complete.zip")

FILES_PART2 = {
    # 1. 微核心主入口 (支援 x86_64 / aarch64 / riscv64)
    "kernel/src/main.rs": r'''#![no_std]
#![no_main]

use core::arch::global_asm;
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

fn kernel_common_main(arch_name: &str, arg0: usize) -> ! {
    unsafe { arch::early_hardware_init(0x90000); }
    kprintln!("==========================================================");
    kprintln!("  ZeroN OS — Pure 64-bit AI-Native Microkernel (v0.1.0)");
    kprintln!("==========================================================");
    kprintln!("[Arch] Target ISA : {}", arch_name);
    kprintln!("[Boot] Boot Arg0  : {:#x}", arg0);
    kprintln!("[Ready] Microkernel passive arbitration mode active.");
    loop {
        unsafe {
            #[cfg(target_arch = "x86_64")] core::arch::asm!("hlt");
            #[cfg(target_arch = "aarch64")] core::arch::asm!("wfe");
            #[cfg(target_arch = "riscv64")] core::arch::asm!("wfi");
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

    # 2. 跨三架構 HAL 分派層
    "kernel/src/arch/mod.rs": r'''#![no_std]
#[cfg(target_arch = "x86_64")] pub mod x86_64;
#[cfg(target_arch = "aarch64")] pub mod aarch64;
#[cfg(target_arch = "riscv64")] pub mod riscv64;

pub unsafe fn early_hardware_init(_stack_top: usize) {
    #[cfg(target_arch = "x86_64")] x86_64::uart::EarlyCom1::init();
}
''',

    # 3. x86_64 啟動、連結腳本與 COM1 UART
    "kernel/src/linker_x86_64.ld": r'''OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)
SECTIONS {
    . = 1M;
    .multiboot2 : ALIGN(8) { KEEP(*(.multiboot2)) }
    .text : ALIGN(4K) { *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { sbss = .; *(COMMON) *(.bss .bss.*) ebss = .; }
}
''',
    "kernel/src/arch/x86_64/mod.rs": "pub mod uart;\n",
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
    mov $boot_pdpt, %eax
    or $0x03, %eax
    mov %eax, boot_pml4
    mov $boot_pd, %eax
    or $0x03, %eax
    mov %eax, boot_pdpt
    mov $0, %ecx
.Lmap:
    mov $0x200000, %eax
    mul %ecx
    or $0x83, %eax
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
    .quad 0x0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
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
    "kernel/src/arch/x86_64/uart.rs": r'''use core::arch::asm;
use core::fmt::{self, Write};
const COM1: u16 = 0x3F8;
unsafe fn outb(p: u16, v: u8) { asm!("out dx, al", in("dx") p, in("al") v, options(nomem, nostack)); }
unsafe fn inb(p: u16) -> u8 { let r: u8; asm!("in al, dx", out("al") r, in("dx") p, options(nomem, nostack)); r }

pub struct EarlyCom1;
impl EarlyCom1 {
    pub fn init() {
        unsafe {
            outb(COM1 + 1, 0x00); outb(COM1 + 3, 0x80); outb(COM1 + 0, 0x01);
            outb(COM1 + 1, 0x00); outb(COM1 + 3, 0x03); outb(COM1 + 2, 0xC7);
        }
    }
    pub fn putchar(&self, c: u8) {
        unsafe { while (inb(COM1 + 5) & 0x20) == 0 {} outb(COM1, c); }
    }
}
impl Write for EarlyCom1 {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        for b in s.bytes() { if b == b'\n' { self.putchar(b'\r'); } self.putchar(b); }
        Ok(())
    }
}
''',

    # 4. ARM64 啟動、連結腳本與 PL011 UART
    "kernel/src/arch/aarch64/linker_aarch64.ld": r'''OUTPUT_ARCH(aarch64)
ENTRY(_start)
SECTIONS {
    . = 0x40080000;
    .text : ALIGN(4K) { KEEP(*(.text.boot)) *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { sbss = .; *(COMMON) *(.bss .bss.*) ebss = .; }
}
''',
    "kernel/src/arch/aarch64/mod.rs": "pub mod uart;\n",
    "kernel/src/arch/aarch64/boot.S": r'''.section .text.boot
.globl _start
_start:
    mov x19, x0
    mrs x0, mpidr_el1
    and x0, x0, #0xFF
    cbnz x0, 2f
    msr daifset, #0xF
    ldr x0, =boot_stack_top
    mov sp, x0
    mov x0, x19
    bl init_kernel
2:  wfe
    b 2b
.section .bss.stack
.align 12
.space 65536
boot_stack_top:
''',
    "kernel/src/arch/aarch64/uart.rs": r'''use core::fmt::{self, Write};
use core::ptr::{read_volatile, write_volatile};
const PL011: usize = 0x0900_0000;
pub struct EarlyPl011;
impl EarlyPl011 {
    pub fn putchar(&self, c: u8) {
        unsafe {
            while (read_volatile((PL011 + 0x18) as *const u32) & (1 << 5)) != 0 {}
            write_volatile(PL011 as *mut u32, c as u32);
        }
    }
}
impl Write for EarlyPl011 {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        for b in s.bytes() { if b == b'\n' { self.putchar(b'\r'); } self.putchar(b); }
        Ok(())
    }
}
''',

    # 5. RISC-V 64 啟動、連結腳本與 NS16550 UART
    "kernel/src/linker.ld": r'''OUTPUT_ARCH(riscv)
ENTRY(_start)
SECTIONS {
    . = 0x80200000;
    .text : ALIGN(4K) { *(.text.entry) *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { sbss = .; *(.bss .bss.*) ebss = .; }
}
''',
    "kernel/src/arch/riscv64/mod.rs": "pub mod uart;\n",
    "kernel/src/arch/riscv64/boot.S": r'''.section .text.entry
.globl _start
_start:
    csrw sie, zero
    la sp, boot_stack_top
    call init_kernel
1:  wfi
    j 1b
.section .bss.stack
.align 12
.space 65536
boot_stack_top:
''',
    "kernel/src/arch/riscv64/uart.rs": r'''use core::fmt::{self, Write};
use core::ptr::{read_volatile, write_volatile};
const UART0: usize = 0x1000_0000;
pub struct EarlyUart;
impl EarlyUart {
    pub fn putchar(&self, c: u8) {
        unsafe {
            while (read_volatile((UART0 + 5) as *const u8) & (1 << 5)) == 0 {}
            write_volatile(UART0 as *mut u8, c);
        }
    }
}
impl Write for EarlyUart {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        for b in s.bytes() { if b == b'\n' { self.putchar(b'\r'); } self.putchar(b); }
        Ok(())
    }
}
''',

    # 6. Host CLI 工具 (zeron-scxmlc & zeron-scdb)
    "tools/zeron-scxmlc/src/main.rs": r'''use std::env;
fn main() {
    let args: Vec<String> = env::args().collect();
    println!("ZeroN SCXML Compiler CLI (args: {:?})", &args[1..]);
}
''',
    "tools/zeron-scdb/src/main.rs": r'''fn main() {
    println!("ZeroN SCXML Semantic Debugger (zeron-scdb v0.1.0)");
}
''',

    # 7. 瀏覽器單檔視覺化 SCXML 編輯器
    "tools/zeron-scxml-editor/index.html": r'''<!DOCTYPE html>
<html lang="zh-TW">
<head><meta charset="UTF-8"><title>ZeroN Visual SCXML Studio</title></head>
<body style="background:#0f172a;color:#e2e8f0;font-family:monospace;padding:20px;">
  <h2>ZeroN OS — Visual SCXML Studio</h2>
  <p>請在此編輯與匯出服務狀態機 (.scxml) 與 &lt;z:brk/&gt; 斷點配置。</p>
</body>
</html>
''',

    # 8. 頂層 Makefile
    "Makefile": r'''TARGET_X86   = x86_64-unknown-none
TARGET_ARM   = aarch64-unknown-none
TARGET_RISCV = riscv64gc-unknown-none-elf

.PHONY: test-e2e build-x86 build-arm64 build-riscv64 build-all-arch run-x86

test-e2e:
	cargo run --release -p zeron-e2e-sim

build-x86:
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" cargo build --release --target $(TARGET_X86) -p zeron-kernel

build-arm64:
	RUSTFLAGS="-C link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld" cargo build --release --target $(TARGET_ARM) -p zeron-kernel
