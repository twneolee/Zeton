# 1. 依序展開三部分原始碼並自動封裝為 zeron-os-jarvis-final.zip
python unpack_zeron.py
python pack_part2_kernel_and_tools.py
python pack_part3_cross_platform.py

# 2. 進入專案目錄，直接執行 E2E 整合測試或建置三架構核心
cd jarvis
cargo run --release -p zeron-e2e-sim
cargo build --release --target x86_64-unknown-none -p zeron-kernel
