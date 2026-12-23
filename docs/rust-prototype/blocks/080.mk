HOST_TOOLS = zeron-scxmlc zeron-scdb
BARE_TARGET = x86_64-unknown-none

# 路徑定義
BUILD_DIR = target
KERNEL_MB2_ELF = $(BUILD_DIR)/$(BARE_TARGET)/release/zeron-kernel
KERNEL_BIOS_ELF = $(BUILD_DIR)/$(BARE_TARGET)/release/zeron-kernel-bios
KERNEL_BIOS_BIN = $(BUILD_DIR)/zeron-kernel-bios.bin
BIOS_MBR_SRC = kernel/src/arch/x86_64/bios_stage1.S
BIOS_MBR_OBJ = $(BUILD_DIR)/bios_stage1.o
BIOS_MBR_BIN = $(BUILD_DIR)/bios_stage1.bin
BIOS_DISK_IMG = $(BUILD_DIR)/zeron-bios.img

.PHONY: all tools libs kernel kernel-bios bios-img servers test-scxml run-qemu run-gui run-bios-gui debug-bios clean

all: tools libs kernel servers

# 1. 編譯開發機 CLI 工具鏈 (zeron-scxmlc & zeron-scdb)
tools:
	cargo build --release -p zeron-scxmlc -p zeron-scdb

# 2. 檢查 no_std 核心共用庫
libs:
	cargo check --release --target $(BARE_TARGET) -p zeron-syscall -p zeron-scxml -p zeron-tensor-ring

# 3. 編譯標準 Multiboot2 版 x86_64 微核心
kernel:
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" \
		cargo build --release --target $(BARE_TARGET) -p zeron-kernel

# 4. 編譯 z-init 系統總管 (內建 SCXML 狀態機與視覺化看板)
servers:
	cargo build --release --target $(BARE_TARGET) -p z-init

# 5. 建置 Legacy BIOS 16-bit MBR 引導磁區 (精確 512 Bytes) 與 0x10000 裸機核心
kernel-bios:
	@mkdir -p $(BUILD_DIR)
	# 組譯 16-bit MBR Stage 1 引導程式
	as --32 $(BIOS_MBR_SRC) -o $(BIOS_MBR_OBJ)
	ld -m elf_i386 -Ttext 0x7C00 --oformat binary $(BIOS_MBR_OBJ) -o $(BIOS_MBR_BIN)
	# 驗證 MBR 大小是否精確為 512 Bytes
	@test $$(wc -c < $(BIOS_MBR_BIN)) -eq 512 || (echo "[錯誤] MBR 大小必須精確為 512 Bytes！" && exit 1)
	# 編譯針對 0x10000 連結的 ZeroN 64-bit 微核心並轉為純二進位檔
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_bios.ld" \
		cargo build --release --target $(BARE_TARGET) -p zeron-kernel
	rust-objcopy --strip-all $(KERNEL_MB2_ELF) -O binary $(KERNEL_BIOS_BIN)

# 6. 將 512B MBR 與微核心二進位檔拼接成 10MB 完整 Legacy BIOS 開機硬碟映像 (zeron-bios.img)
bios-img: kernel-bios
	cat $(BIOS_MBR_BIN) $(KERNEL_BIOS_BIN) > $(BIOS_DISK_IMG)
	truncate -s 10M $(BIOS_DISK_IMG)
	@echo "[成功] 已生成 Legacy BIOS 開機硬碟映像: $(BIOS_DISK_IMG) (10MB)"

# 7. 一鍵生成 zeron-bios.img 並從傳統 BIOS 模式啟動 QEMU 圖形視窗！
run-bios-gui: bios-img
	qemu-system-x86_64 \
		-m 512M \
		-vga std \
		-serial stdio \
		-drive format=raw,file=$(BIOS_DISK_IMG)

# 8. 啟動 Legacy BIOS 模式並暫停等待 GDB / zeron-scdb 連線除錯
debug-bios: bios-img
	qemu-system-x86_64 \
		-m 512M \
		-vga std \
		-serial stdio \
		-drive format=raw,file=$(BIOS_DISK_IMG) \
		-s -S

# 9. Multiboot2 現代模式啟動 (純文字 / 圖形)
run-qemu: kernel
	qemu-system-x86_64 -m 512M -nographic -serial mon:stdio -kernel $(KERNEL_MB2_ELF)

run-gui: kernel
	qemu-system-x86_64 -m 512M -vga std -serial stdio -kernel $(KERNEL_MB2_ELF)

# 10. 測試獨立 SCXML 轉換器與熱替換驗證管線
test-scxml: tools
	./target/release/zeron-scxmlc compile \
		--input servers/z-init/z_init.scxml \
		--symbols servers/z-init/z_init.actions.json \
		--output target/z_init_override.scbin
	./target/release/zeron-scxmlc inspect target/z_init_override.scbin

clean:
	cargo clean
	rm -f $(BIOS_MBR_OBJ) $(BIOS_MBR_BIN) $(KERNEL_BIOS_BIN) $(BIOS_DISK_IMG)
