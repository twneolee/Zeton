#!/usr/bin/env python3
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
