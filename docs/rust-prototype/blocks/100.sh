# 1. 安裝三大 64 位元裸機編譯目標 (x86_64 / aarch64 / riscv64gc)
make setup-targets

# 2. 一鍵編譯驗證三大架構微核心與所有 User Space 服務
make build-all-arch

# 3. 啟動 x86_64 QEMU 圖形視窗 (顯示 z-init 狀態看板 + z-tensor-pool 3D 旋轉立方體)
make run-x86-gui

# 4. 生成 10MB Legacy BIOS 開機硬碟映像 (512B 16-bit MBR) 並從傳統 BIOS 模式啟動
make run-bios-gui

# 5. 啟動 ARM64 或 RISC-V 64 QEMU 模擬器
make run-arm64
make run-riscv64

# 6. 測試 SCXML 獨立轉換與熱替換驗證管線
make test-scxml
