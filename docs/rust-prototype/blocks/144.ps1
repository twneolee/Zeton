# Windows PowerShell 寫法
$env:RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld"
cargo build --release --target x86_64-unknown-none -p zeron-kernel
