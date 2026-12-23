from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")

FILES_PART3 = {
    # 1. 跨平台統一連結腳本配置（Windows PowerShell / macOS / Linux 完全免設 RUSTFLAGS 環境變數）
    ".cargo/config.toml": r'''[target.x86_64-unknown-none]
rustflags = ["-C", "link-arg=-Tkernel/src/linker_x86_64.ld"]

[target.aarch64-unknown-none]
rustflags = ["-C", "link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld"]

[target.riscv64gc-unknown-none-elf]
rustflags = ["-C", "link-arg=-Tkernel/src/linker.ld"]
''',

    # 2. 跨平台免 GNU Binutils 的 Legacy BIOS 映像打包腳本 (改用 Rust 內建 llvm-mc + rust-lld + rust-objcopy)
    "tools/build_bios.py": r'''#!/usr/bin/env python3
import os
import subprocess
import sys
from pathlib import Path

def find_llvm_mc() -> str:
    sysroot = subprocess.check_output(["rustc", "--print", "sysroot"], text=True).strip()
    rustlib = Path(sysroot) / "lib" / "rustlib"
    for p in rustlib.rglob("llvm-mc*"):
        if p.is_file():
            return str(p)
    raise RuntimeError("找不到 llvm-mc，請先執行: rustup component add llvm-tools-preview")

def run(cmd: list[str]):
    print("[CMD]", " ".join(cmd))
    subprocess.run(cmd, check=True)

def main():
    build_dir = Path("target")
    build_dir.mkdir(exist_ok=True)

    mbr_src = Path("kernel/src/arch/x86_64/bios_stage1.S")
    mbr_obj = build_dir / "bios_stage1.o"
    mbr_bin = build_dir / "bios_stage1.bin"
    kernel_elf = build_dir / "x86_64-unknown-none" / "release" / "zeron-kernel"
    kernel_bin = build_dir / "zeron-kernel-bios.bin"
    initrd_img = build_dir / "initrd-x86_64.zimg"
    disk_img = build_dir / "zeron-bios.img"

    # 1. 使用 Rust 內建 LLVM 組譯 16-bit MBR
    llvm_mc = find_llvm_mc()
    run([llvm_mc, "-triple=i386-unknown-none", "-filetype=obj", str(mbr_src), "-o", str(mbr_obj)])

    # 2. 使用 rust-lld 連結為精確 512 Bytes 扁平二進位檔
    run(["rust-lld", "-flavor", "gnu", "-m", "elf_i386", "-Ttext=0x7C00", "--oformat", "binary", str(mbr_obj), "-o", str(mbr_bin)])

    mbr_data = mbr_bin.read_bytes()
    if len(mbr_data) != 512:
        raise RuntimeError(f"MBR 大小異常 ({len(mbr_data)} bytes)，必須精確為 512 Bytes！")

    # 3. 編譯 Legacy BIOS 專用 0x10000 連結位址的 64-bit 微核心
    env = os.environ.copy()
    env["RUSTFLAGS"] = "-C link-arg=-Tkernel/src/linker_bios.ld"
    subprocess.run(["cargo", "build", "--release", "--target", "x86_64-unknown-none", "-p", "zeron-kernel"], env=env, check=True)

    # 4. 使用 rust-objcopy 轉為純二進位映像
    run(["rust-objcopy", "--strip-all", str(kernel_elf), "-O", "binary", str(kernel_bin)])

    # 5. 跨平台純 Python 拼接 MBR + 微核心 + InitRD 並填充為 16MB 開機磁碟映像
    combined = mbr_data + kernel_bin.read_bytes()
    if initrd_img.exists():
        combined += initrd_img.read_bytes()
    padded_disk = combined.ljust(16 * 1024 * 1024, b"\x00")
    disk_img.write_bytes(padded_disk)

    print(f"[成功] 已使用純 LLVM 工具鏈生成跨平台 BIOS 開機映像: {disk_img} (16MB)")

if __name__ == "__main__":
    main()
''',

    # 3. 完整版 Legacy BIOS 16-bit MBR 啟動程式碼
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

    # 透過 BIOS INT 0x13 讀取後續核心磁區至 0x10000
    mov $dap_packet, %si
    mov $0x42, %ah
    mov (boot_drive), %dl
    int $0x13
    jc disk_error

    # 切換 VBE 1024x768x32 圖形模式
    mov $0x4F02, %ax
    mov $0x4118, %bx
    int $0x10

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
    jmp $0x08, $0x10000

boot_drive: .byte 0
.align 4
dap_packet:
    .byte 0x10
    .byte 0
    .word 128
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

.org 510
.word 0xAA55
''',

    "kernel/src/linker_bios.ld": r'''OUTPUT_FORMAT(elf64-x86-64)
ENTRY(bios_kernel_entry)
SECTIONS {
    . = 0x10000;
    .text : ALIGN(16) { *(.text.bios_entry) *(.text .text.*) }
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { sbss = .; *(COMMON) *(.bss .bss.*) ebss = .; }
}
''',

    # 4. 跨平台免 GNU Binutils 統一 Makefile (依賴 .cargo/config.toml 與 tools/build_bios.py)
    "Makefile": r'''TARGET_X86   = x86_64-unknown-none
TARGET_ARM   = aarch64-unknown-none
TARGET_RISCV = riscv64gc-unknown-none-elf

BUILD_DIR    = target
USER_CRATES  = -p z-init -p z-hald -p z-npud -p z-agentd -p z-actd -p z-linux-shim

.PHONY: setup-tools test-e2e build-x86 build-arm64 build-riscv64 build-all-arch bios-img run-x86 run-bios-gui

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

# 跨平台純 LLVM 建置 Legacy BIOS 開機硬碟映像 (Windows / macOS / Linux 通用)
bios-img: build-x86
	python3 tools/build_bios.py

run-x86: build-x86
	qemu-system-x86_64 -m 512M -nographic -serial mon:stdio -kernel $(BUILD_DIR)/$(TARGET_X86)/release/zeron-kernel

run-bios-gui: bios-img
	qemu-system-x86_64 -m 512M -vga std -serial stdio -drive format=raw,file=$(BUILD_DIR)/zeron-bios.img
''',
}

def main():
    for rel, content in FILES_PART3.items():
        p = ROOT / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8")

    with zipfile.ZipFile(ZIP_NAME, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for p in ROOT.rglob("*"):
            if p.is_file():
                zf.write(p, p.as_posix())

    print(f"[完成] 全部跨平台設定與完整原始碼已封裝至 '{ZIP_NAME}'！")

if __name__ == "__main__":
    main()
