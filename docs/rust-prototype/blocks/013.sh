# 1. 安裝 RISC-V 64 裸機編譯目標與 objcopy 工具
rustup target add riscv64gc-unknown-none-elf
cargo install cargo-binutils && rustup component add llvm-tools-preview

# 2. 編譯並啟動 ZeroN OS 模擬器
make run
