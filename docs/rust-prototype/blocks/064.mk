HOST_TOOLS = zeron-scxmlc zeron-scdb
BARE_TARGET = x86_64-unknown-none
KERNEL_ELF = target/$(BARE_TARGET)/release/zeron-kernel
ZINIT_ELF = target/$(BARE_TARGET)/release/z-init

.PHONY: all tools libs kernel servers test-scxml run-qemu debug-qemu clean

all: tools libs kernel servers

# 1. 編譯開發機 CLI 工具鏈 (zeron-scxmlc 轉換器 & zeron-scdb 除錯器)
tools:
	cargo build --release -p zeron-scxmlc -p zeron-scdb

# 2. 編譯與執行 no_std 核心函式庫單元測試 (驗證無鎖佇列與雙模 SCXML 狀態機)
libs:
	cargo check --release --target $(BARE_TARGET) -p zeron-syscall -p zeron-scxml -p zeron-tensor-ring

# 3. 編譯 x86_64 ZeroN 微核心 (套用專屬連結腳本)
kernel:
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" \
		cargo build --release --target $(BARE_TARGET) -p zeron-kernel

# 4. 編譯 z-init 總管 (自動觸發 build.rs 將 z_init.scxml 編譯為內建 .scbin)
servers:
	cargo build --release --target $(BARE_TARGET) -p z-init

# 5. 一鍵測試獨立 SCXML 轉換器與熱替換驗證管線
test-scxml: tools
	./target/release/zeron-scxmlc compile \
		--input servers/z-init/z_init.scxml \
		--symbols servers/z-init/z_init.actions.json \
		--output target/z_init_override.scbin
	./target/release/zeron-scxmlc inspect target/z_init_override.scbin

# 6. 啟動 QEMU x86_64 模擬器運行 ZeroN 微核心
run-qemu: kernel
	qemu-system-x86_64 \
		-m 512M \
		-nographic \
		-serial mon:stdio \
		-kernel $(KERNEL_ELF)

# 7. 啟動 QEMU 並暫停等待 GDB / zeron-scdb 連線除錯
debug-qemu: kernel
	qemu-system-x86_64 \
		-m 512M \
		-nographic \
		-serial mon:stdio \
		-kernel $(KERNEL_ELF) \
		-s -S

clean:
	cargo clean
