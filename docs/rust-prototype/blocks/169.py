from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART11 = {
    # 1. AP 核心 16-bit -> 32-bit -> 64-bit 獨立跳板組語 (複製至實體位址 0x8000)
    "kernel/src/arch/x86_64/ap_trampoline.S": r'''.section .rodata
.globl ap_trampoline_start
.globl ap_trampoline_end
.align 16

ap_trampoline_start:
.code16
    cli
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss

    # 計算相對位址載入 32-bit GDT (0x8000 基底)
    lgdt (0x8000 + ap_gdt32_ptr - ap_trampoline_start)

    mov %cr0, %eax
    or $0x01, %eax
    mov %eax, %cr0

    ljmp $0x08, $(0x8000 + ap_pm32 - ap_trampoline_start)

.code32
ap_pm32:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss

    # 開啟 PAE 並沿用 BSP 已建好的頁表 (從 0x8F00 讀取 PML4 位址)
    mov %cr4, %eax
    or $(1 << 5), %eax
    mov %eax, %cr4

    mov (0x8F00), %eax
    mov %eax, %cr3

    # 開啟 EFER.LME 進入 64-bit Long Mode
    mov $0xC0000080, %ecx
    rdmsr
    or $(1 << 8), %eax
    wrmsr

    mov %cr0, %eax
    or $(1 << 31), %eax
    mov %eax, %cr0

    lgdt (0x8000 + ap_gdt64_ptr - ap_trampoline_start)
    ljmp $0x08, $(0x8000 + ap_lm64 - ap_trampoline_start)

.code64
ap_lm64:
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss

    # 讀取 AP 專屬堆疊頂端 (0x8F08) 與 Rust 入口位址 (0x8F10)
    mov (0x8F08), %rsp
    mov (0x8F10), %rax
    call *%rax

1:  hlt
    jmp 1b

.align 8
ap_gdt32:
    .quad 0x0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
ap_gdt32_ptr:
    .word . - ap_gdt32 - 1
    .long (0x8000 + ap_gdt32 - ap_trampoline_start)

.align 8
ap_gdt64:
    .quad 0x0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
ap_gdt64_ptr:
    .word . - ap_gdt64 - 1
    .quad (0x8000 + ap_gdt64 - ap_trampoline_start)

ap_trampoline_end:
''',

    # 2. SMP 多核管理與 Local APIC INIT-SIPI-SIPI 喚醒器 (kernel/src/arch/x86_64/smp.rs)
    "kernel/src/arch/x86_64/smp.rs": r'''use core::arch::{asm, global_asm};
use core::ptr::{copy_nonoverlapping, read_volatile, write_volatile};
use core::sync::atomic::{AtomicUsize, Ordering};
use crate::kprintln;

global_asm!(include_str!("ap_trampoline.S"));

const LAPIC_BASE: usize    = 0xFEE0_0000;
const LAPIC_ID: usize      = LAPIC_BASE + 0x020;
const LAPIC_ICR_LOW: usize = LAPIC_BASE + 0x300;
const LAPIC_ICR_HI: usize  = LAPIC_BASE + 0x310;

const TRAMPOLINE_PA: usize = 0x8000; // SIPI Vector 0x08 -> 0x8000
const MAILBOX_PML4: usize  = 0x8F00;
const MAILBOX_STACK: usize = 0x8F08;
const MAILBOX_ENTRY: usize = 0x8F10;

static ONLINE_CPUS: AtomicUsize = AtomicUsize::new(1); // BSP (Core 0) 預設在線
static mut AP_STACKS: [[u8; 16384]; 7] = [[0; 16384]; 7];

extern "C" {
    static ap_trampoline_start: u8;
    static ap_trampoline_end: u8;
}

fn delay_cycles(count: usize) {
    for _ in 0..count {
        unsafe { asm!("pause"); }
    }
}

/// 獲取當前執行核心的硬體 Local APIC ID
pub fn current_cpu_id() -> usize {
    unsafe { (read_volatile(LAPIC_ID as *const u32) >> 24) as usize }
}

/// BSP 執行：複製跳板並發送 INIT-SIPI-SIPI 喚醒所有輔助核心 (AP)
pub unsafe fn boot_all_aps(ap_entry_fn: extern "C" fn() -> !) {
    let start_ptr = &ap_trampoline_start as *const u8;
    let end_ptr = &ap_trampoline_end as *const u8;
    let len = end_ptr as usize - start_ptr as usize;

    // 1. 將 AP 實模式跳板複製到實體位址 0x8000
    copy_nonoverlapping(start_ptr, TRAMPOLINE_PA as *mut u8, len);

    // 2. 填入控制信箱 (當前 CR3 頁表、AP 堆疊與 Rust 進入點)
    let cr3: usize;
    asm!("mov {}, cr3", out(reg) cr3);
    write_volatile(MAILBOX_PML4 as *mut u32, cr3 as u32);
    write_volatile(MAILBOX_STACK as *mut u64, ((&raw const AP_STACKS[0] as usize) + 16384) as u64);
    write_volatile(MAILBOX_ENTRY as *mut u64, ap_entry_fn as usize as u64);

    // 3. 發送 INIT IPI (All Excluding Self = 0b11 << 18, Delivery Mode INIT = 0b101 << 8, Level Assert = 1 << 14)
    write_volatile(LAPIC_ICR_HI as *mut u32, 0);
    write_volatile(LAPIC_ICR_LOW as *mut u32, 0x000C_4500);
    delay_cycles(5_000_000);

    // 4. 連續發送兩次 Startup IPI (SIPI, Vector = 0x08 -> 跳轉至 0x8000)
    for _ in 0..2 {
        write_volatile(LAPIC_ICR_HI as *mut u32, 0);
        write_volatile(LAPIC_ICR_LOW as *mut u32, 0x000C_4608);
        delay_cycles(1_000_000);
    }

    delay_cycles(5_000_000);
    let total = ONLINE_CPUS.load(Ordering::Acquire);
    kprintln!("[SMP  ] 多核喚醒完成！目前系統在線核心總數: {} Cores", total);
}

/// 所有 AP 核心進入 64-bit Long Mode 後的第一個 Rust 入口
#[no_mangle]
pub extern "C" fn ap_rust_entry() -> ! {
    let cpu_id = current_cpu_id();
    let online_idx = ONLINE_CPUS.fetch_add(1, Ordering::AcqRel);

    // 為後續可能同時喚醒的其他 AP 核心遞增堆疊指標
    if online_idx < 7 {
        unsafe {
            let next_rsp = (&raw const AP_STACKS[online_idx] as usize) + 16384;
            write_volatile(MAILBOX_STACK as *mut u64, next_rsp as u64);
        }
    }

    kprintln!("[SMP  ] AP Core #{} 已成功上線 (64-bit Long Mode Ready)！", cpu_id);

    // AP 核心進入低功耗並行待命迴圈（可接手獨立執行 z-npud 推論排程）
    loop {
        unsafe { asm!("hlt"); }
    }
}
''',

    # 3. 更新 x86_64 模組匯出 smp
    "kernel/src/arch/x86_64/mod.rs": "pub mod idt;\npub mod sched;\npub mod smp;\npub mod syscall;\npub mod uart;\npub mod vga;\npub mod vspace;\n",

    # 4. 更新 Makefile 增加 -smp 2 啟動參數
    "Makefile": r'''TARGET_X86   = x86_64-unknown-none
TARGET_ARM   = aarch64-unknown-none
TARGET_RISCV = riscv64gc-unknown-none-elf

BUILD_DIR    = target
USER_CRATES  = -p z-init -p z-hald -p z-npud -p z-agentd -p z-actd -p z-linux-shim

.PHONY: setup-tools test-e2e build-x86 build-arm64 build-riscv64 build-all-arch bios-img run-x86 run-x86-smp run-bios-gui

setup-tools:
	rustup target add $(TARGET_X86) $(TARGET_ARM) $(TARGET_RISCV)
	rustup component add llvm-tools-preview
	cargo install cargo-binutils

test-e2e:
	cargo run --release -p zeron-e2e-sim

build-x86:
	cargo build --release --target $(TARGET_X86) -p zeron-kernel $(USER_CRATES)

build-arm64:
	cargo build --release --target $(TARGET_ARM) -p zeron-kernel $(USER_CRATES)

build-riscv64:
	cargo build --release --target $(TARGET_RISCV) -p zeron-kernel $(USER_CRATES)
	rust-objcopy --strip-all $(BUILD_DIR)/$(TARGET_RISCV)/release/zeron-kernel -O binary $(BUILD_DIR)/zeron-kernel-riscv64.bin

build-all-arch: build-x86 build-arm64 build-riscv64

bios-img: build-x86
	python3 tools/build_bios.py

run-x86: build-x86
	qemu-system-x86_64 -m 512M -nographic -serial mon:stdio -kernel $(BUILD_DIR)/$(TARGET_X86)/release/zeron-kernel

# 以 2 顆 CPU 核心啟動 QEMU 驗證 SMP 多核喚醒與并行排程！
run-x86-smp: build-x86
	qemu-system-x86_64 -smp 2 -m 512M -nographic -serial mon:stdio -kernel $(BUILD_DIR)/$(TARGET_X86)/release/zeron-kernel

run-bios-gui: bios-img
	qemu-system-x86_64 -m 512M -vga std -serial stdio -drive format=raw,file=$(BUILD_DIR)/zeron-bios.img
''',
}

def main():
    for rel, content in FILES_PART11.items():
        p = ROOT / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8")

    with zipfile.ZipFile(ZIP_NAME, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for p in ROOT.rglob("*"):
            if any(part in EXCLUDE_DIRS for part in p.parts):
                continue
            if p.is_file():
                zf.write(p, p.as_posix())

    size_kb = ZIP_NAME.stat().st_size / 1024 if ZIP_NAME.exists() else 0.0
    print(f"[完成] 已實作 SMP 多核喚醒 (INIT-SIPI-SIPI) 並更新 '{ZIP_NAME}' ({size_kb:.1f} KB)")

if __name__ == "__main__":
    main()
