# 編譯 ARM64 核心 (.cargo/config.toml 已自動帶入 linker_aarch64.ld)
cargo build --release --target aarch64-unknown-none -p zeron-kernel

# 啟動 ARM64 QEMU 虛擬機驗證串口輸出
qemu-system-aarch64 -machine virt -cpu cortex-a72 -m 512M -nographic \
    -kernel target/aarch64-unknown-none/release/zeron-kernel
