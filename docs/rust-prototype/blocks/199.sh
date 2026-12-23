# 編譯 RISC-V 64 核心 (.cargo/config.toml 已自動帶入 linker.ld)
cargo build --release --target riscv64gc-unknown-none-elf -p zeron-kernel

# 啟動 RISC-V 64 QEMU 虛擬機驗證串口輸出
qemu-system-riscv64 -machine virt -m 512M -nographic -bios default \
    -kernel target/riscv64gc-unknown-none-elf/release/zeron-kernel
