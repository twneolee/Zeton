# 1. 安裝 Rust 內建的 LLVM 二進位工具集 (包含 llvm-objcopy, llvm-mc, llvm-objdump 等)
rustup component add llvm-tools-preview

# 2. 安裝跨平台包裝指令 (提供 rust-objcopy, rust-lld, rust-nm 等全域命令)
cargo install cargo-binutils
