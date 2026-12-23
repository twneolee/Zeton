from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART4 = {
    # 1. x86_64 VGA 80x25 文字緩衝區 (0xB8000) 輔助輸出
    "kernel/src/arch/x86_64/vga.rs": r'''use core::ptr::write_volatile;

const VGA_BUF: usize = 0xB8000;
const VGA_COLS: usize = 80;
const VGA_ROWS: usize = 25;

pub struct VgaText {
    row: usize,
    col: usize,
    attr: u8,
}

impl VgaText {
    pub const fn new(attr: u8) -> Self {
        Self { row: 0, col: 0, attr }
    }

    pub fn clear(&mut self) {
        for r in 0..VGA_ROWS {
            for c in 0..VGA_COLS {
                self.put_cell(r, c, b' ', self.attr);
            }
        }
        self.row = 0;
        self.col = 0;
    }

    fn put_cell(&self, r: usize, c: usize, ch: u8, attr: u8) {
        let idx = r * VGA_COLS + c;
        let val = ((attr as u16) << 8) | (ch as u16);
        unsafe { write_volatile((VGA_BUF as *mut u16).add(idx), val); }
    }

    pub fn write_str(&mut self, s: &str) {
        for b in s.bytes() {
            if b == b'\n' {
                self.row = (self.row + 1).min(VGA_ROWS - 1);
                self.col = 0;
                continue;
            }
            if self.col >= VGA_COLS {
                self.row = (self.row + 1).min(VGA_ROWS - 1);
                self.col = 0;
            }
            self.put_cell(self.row, self.col, b, self.attr);
            self.col += 1;
        }
    }
}
''',

    # 2. 擴充 x86_64 模組匯出 vga
    "kernel/src/arch/x86_64/mod.rs": "pub mod uart;\npub mod vga;\n",

    # 3. 修正 Legacy BIOS 16-bit -> 32-bit -> 64-bit 長模式跳板 (不再直接跳 64-bit 入口)
    "kernel/src/arch/x86_64/bios_stage1.S": r'''.code16
.section .text
.globl _bios_start

_bios_start:
    cli
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x7C00, %sp
    sti
    mov %dl, (boot_drive)

    # 讀取後續磁區至 0x10000 (64 sectors = 32KB)
    mov $dap_packet, %si
    mov $0x42, %ah
    mov (boot_drive), %dl
    int $0x13
    jc disk_error

    # 開啟 Fast A20
    in $0x92, %al
    or $0x02, %al
    out %al, $0x92

    # 進入 32-bit 保護模式
    cli
    lgdt gdt32_ptr
    mov %cr0, %eax
    or $0x01, %eax
    mov %eax, %cr0
    ljmp $0x08, $protected_mode_32

disk_error:
    hlt
    jmp disk_error

.code32
protected_mode_32:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x90000, %esp

    # 建立 identity paging (前 1GB 2MB 大頁)
    mov $bios_pml4, %eax
    mov $bios_pdpt, %ebx
    or $0x03, %ebx
    mov %ebx, (%eax)

    mov $bios_pdpt, %eax
    mov $bios_pd, %ebx
    or $0x03, %ebx
    mov %ebx, (%eax)

    xor %ecx, %ecx
.Lmap_bios:
    mov $0x200000, %eax
    mul %ecx
    or $0x83, %eax
    mov %eax, bios_pd(,%ecx,8)
    inc %ecx
    cmp $512, %ecx
    jne .Lmap_bios

    # 啟用 PAE + Long Mode (EFER.LME) + Paging
    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4

    mov $bios_pml4, %eax
    mov %eax, %cr3

    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr

    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0

    lgdt gdt64_bios_ptr
    ljmp $0x08, $bios_long_mode_entry

.code64
bios_long_mode_entry:
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x90000, %rsp
    mov $0x10000, %rax
    jmp *%rax

boot_drive: .byte 0
.align 4
dap_packet:
    .byte 0x10
    .byte 0
    .word 64
    .word 0x0000
    .word 0x1000
    .quad 1

.align 8
gdt32:
    .quad 0x0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
gdt32_ptr:
    .word . - gdt32 - 1
    .quad gdt32

.align 8
gdt64_bios:
    .quad 0x0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
gdt64_bios_ptr:
    .word . - gdt64_bios - 1
    .quad gdt64_bios

.align 4096
bios_pml4: .space 4096
bios_pdpt: .space 4096
bios_pd:   .space 4096

.org 510
.word 0xAA55
''',

    # 4. 微核心主入口補上 VGA 綠字開機畫面 (x86_64)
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

    #[cfg(target_arch = "x86_64")]
    {
        let mut vga = arch::x86_64::vga::VgaText::new(0x0A); // 黑底亮綠
        vga.clear();
        vga.write_str("ZeroN OS v0.1.0 (x86_64 Long Mode)\n");
        vga.write_str("Microkernel ready. Waiting for SCXML services...\n");
    }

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

    # 5. E2E 測試加入終端機版 SCXML 即時跑馬燈 (ANSI 刷新)
    "tests/e2e_simulation/src/main.rs": r'''use std::io::{self, Write};
use std::sync::atomic::{AtomicU64, Ordering};
use std::thread;
use std::time::{Duration, Instant};

const RING_MAGIC: u32 = 0x5A54_504C;

#[repr(C, align(64))]
#[derive(Clone, Copy, Debug, Default)]
struct TensorSlotDesc {
    slot_id: u32,
    dtype: u16,
    ndim: u16,
    byte_len: usize,
    data_offset: usize,
    shape: [u32; 4],
    timestamp_ns: u64,
    flags: u64,
}

#[repr(C, align(64))]
struct CachePaddedAtomicU64 { value: AtomicU64 }

#[repr(C, align(64))]
struct TensorRingHeader {
    magic: u32,
    capacity: u32,
    slot_stride: usize,
    arena_offset: usize,
    _pad0: [u8; 40],
    head: CachePaddedAtomicU64,
    tail: CachePaddedAtomicU64,
}

struct ZeroCopyTensorRing<'a> {
    header: &'a mut TensorRingHeader,
    descs: &'a mut [TensorSlotDesc],
    arena_base: *mut u8,
}

impl<'a> ZeroCopyTensorRing<'a> {
    unsafe fn init_in_place(shm_base: *mut u8, capacity: u32, slot_stride: usize) -> Self {
        let header_size = std::mem::size_of::<TensorRingHeader>();
        let descs_size = (capacity as usize) * std::mem::size_of::<TensorSlotDesc>();
        let arena_offset = (header_size + descs_size + 4095) & !4095;

        let header = &mut *(shm_base as *mut TensorRingHeader);
        header.magic = RING_MAGIC;
        header.capacity = capacity;
        header.slot_stride = slot_stride;
        header.arena_offset = arena_offset;
        header.head.value = AtomicU64::new(0);
        header.tail.value = AtomicU64::new(0);

        let descs = std::slice::from_raw_parts_mut(shm_base.add(header_size) as *mut TensorSlotDesc, capacity as usize);
        for (i, d) in descs.iter_mut().enumerate() {
            *d = TensorSlotDesc { slot_id: i as u32, data_offset: arena_offset + i * slot_stride, ..Default::default() };
        }
        Self { header, descs, arena_base: shm_base.add(arena_offset) }
    }

    fn try_acquire_write(&mut self) -> Option<(&mut TensorSlotDesc, &mut [u8])> {
        let cap = self.header.capacity as u64;
        let head = self.header.head.value.load(Ordering::Relaxed);
        let tail = self.header.tail.value.load(Ordering::Acquire);
        if head.wrapping_sub(tail) >= cap { return None; }
        let idx = (head & (cap - 1)) as usize;
        let stride = self.header.slot_stride;
        let buf = unsafe { std::slice::from_raw_parts_mut(self.arena_base.add(idx * stride), stride) };
        Some((&mut self.descs[idx], buf))
    }

    fn commit_write(&mut self) -> u32 {
        let cap = self.header.capacity as u64;
        let head = self.header.head.value.load(Ordering::Relaxed);
        let slot = (head & (cap - 1)) as u32;
        self.header.head.value.store(head.wrapping_add(1), Ordering::Release);
        slot
    }

    fn try_peek_read(&self) -> Option<(&TensorSlotDesc, &[u8])> {
        let cap = self.header.capacity as u64;
        let tail = self.header.tail.value.load(Ordering::Relaxed);
