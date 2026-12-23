# 1. 編譯 Host 工具鏈並測試 SCXML 符號驗證與 .scbin 轉換
make test-scxml

# 2. 一鍵同時編譯 x86_64、ARM64 與 RISC-V 64 三大平台微核心與所有服務
make build-all-arch

# 3. 啟動首發 x86_64 QEMU 觀察開機輸出
make run-x86
