# ==============================================================================
# ZeroN OS (jarvis) — 三架構大一統與全生態建置腳本
# 支援平台: x86_64 (首發 / 含 Legacy BIOS & Multiboot2) | ARM64 | RISC-V 64
# ==============================================================================

TARGET_X86   = x86_64-unknown-none
TARGET_ARM   = aarch64-unknown-none
TARGET_RISCV = riscv64gc-unknown-none-elf

BUILD_DIR    = target

# 各架構產出路徑
KERNEL_X86_ELF   = $(BUILD_DIR)/$(TARGET_X86)/release/zeron-kernel
KERNEL_ARM_ELF   = $(BUILD_DIR)/$(TARGET_ARM)/release/zeron-kernel
KERNEL_RISCV_ELF = $(BUILD_DIR)/$(TARGET_RISCV)/release/zeron-kernel
KERNEL_RISCV_BIN = $(BUILD_DIR)/zeron-kernel-riscv64.bin

# Legacy BIOS 相關路徑
KERNEL_BIOS_BIN  = $(BUILD_DIR)/zeron-kernel-bios.bin
BIOS_MBR_SRC     = kernel/src/arch/x86_64/bios_stage1.S
BIOS_MBR_OBJ     = $(BUILD_DIR)/bios_stage1.o
BIOS_MBR_BIN     = $(BUILD_DIR)/bios_stage1.bin
BIOS_DISK_IMG    = $(BUILD_DIR)/zeron-bios.img

# 共用 User Space 服務套件清單
USER_CRATES = -p z-init -p z-linux-shim
LIB_CRATES  = -p zeron-syscall -p zeron-scxml -p zeron-tensor-ring

.PHONY: all setup-targets tools build-x86 build-arm64 build-riscv64 build-all-arch \
        bios-img run-x86 run-x86-gui run-bios-gui run-arm64 run-riscv64 test-scxml clean

all: tools build-all-arch

# 0. 一鍵安裝三大 64 位元裸機編譯目標
setup-targets:
	rustup target add $(TARGET_X86) $(TARGET_ARM) $(TARGET_RISCV)

# 1. 編譯開發機 CLI 工具鏈 (zeron-scxmlc 轉換器 & zeron-scdb 除錯器)
tools:
	cargo build --release -p zeron-scxmlc -p zeron-scdb

# 2. 建置第一階段首發架構：x86_64 (微核心 + 共用庫 + z-init + z-linux-shim)
build-x86:
	cargo check --release --target $(TARGET_X86) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" \
		cargo build --release --target $(TARGET_X86) -p zeron-kernel
	cargo build --release --target $(TARGET_X86) $(USER_CRATES)

# 3. 建置第二階段架構：ARM64 / aarch64 (微核心 + 共用庫 + z-init + z-linux-shim)
build-arm64:
	cargo check --release --target $(TARGET_ARM) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld" \
		cargo build --release --target $(TARGET_ARM) -p zeron-kernel
	cargo build --release --target $(TARGET_ARM) $(USER_CRATES)

# 4. 建置第三階段架構：RISC-V 64 / riscv64gc (微核心 + 共用庫 + z-init + z-linux-shim)
build-riscv64:
	cargo check --release --target $(TARGET_RISCV) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker.ld" \
		cargo build --release --target $(TARGET_RISCV) -p zeron-kernel
	rust-objcopy --strip-all $(KERNEL_RISCV_ELF) -O binary $(KERNEL_RISCV_BIN)
	cargo build --release --target $(TARGET_RISCV) $(USER_CRATES)

# 5. 三架構大一統同步驗證（確保所有程式碼在三大 64 位元平台零錯誤編譯！）
build-all-arch: build-x86 build-arm64 build-riscv64
	@echo "=================================================================="
	@echo "  ✅ 三大 64 位元架構 (x86_64 / ARM64 / RISC-V 64) 全部同步編譯通過！"
	@echo "  ✅ 已包含: 微核心 + z-init + z-linux-shim + 雙模 SCXML 引擎"
	@echo "=================================================================="

# 6. 建置 Legacy BIOS 512B MBR 與 10MB 開機硬碟映像 (zeron-bios.img)
bios-img:
	@mkdir -p $(BUILD_DIR)
	as --32 $(BIOS_MBR_SRC) -o $(BIOS_MBR_OBJ)
	ld -m elf_i386 -Ttext 0x7C00 --oformat binary $(BIOS_MBR_OBJ) -o $(BIOS_MBR_BIN)
	@test $$(wc -c < $(BIOS_MBR_BIN)) -eq 512 || (echo "[錯誤] MBR 必須精確為 512 Bytes！" && exit 1)
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_bios.ld" \
		cargo build --release --target $(TARGET_X86) -p zeron-kernel
	rust-objcopy --strip-all $(KERNEL_X86_ELF) -O binary $(KERNEL_BIOS_BIN)
	cat $(BIOS_MBR_BIN) $(KERNEL_BIOS_BIN) > $(BIOS_DISK_IMG)
	truncate -s 10M $(BIOS_DISK_IMG)

# 7. 各平台 QEMU 快速啟動指令
run-x86: build-x86
	qemu-system-x86_64 -m 512M -nographic -serial mon:stdio -kernel $(KERNEL_X86_ELF)

run-x86-gui: build-x86
	qemu-system-x86_64 -m 512M -vga std -serial stdio -kernel $(KERNEL_X86_ELF)

run-bios-gui: bios-img
	qemu-system-x86_64 -m 512M -vga std -serial stdio -drive format=raw,file=$(BIOS_DISK_IMG)

run-arm64: build-arm64
	qemu-system-aarch64 -machine virt -cpu cortex-a72 -m 512M -nographic -kernel $(KERNEL_ARM_ELF)

run-riscv64: build-riscv64
	qemu-system-riscv64 -machine virt -m 512M -nographic -bios default -kernel $(KERNEL_RISCV_BIN)

# 8. 驗證 SCXML 獨立轉換與熱替換管線 (測試 z-init 與 z-linux-shim 流程)
test-scxml: tools
	./target/release/zeron-scxmlc compile \
		--input servers/z-init/z_init.scxml \
		--symbols servers/z-init/z_init.actions.json \
		--output target/z_init_override.scbin
	./target/release/zeron-scxmlc inspect target/z_init_override.scbin

clean:
	cargo clean
	rm -f $(BIOS_MBR_OBJ) $(BIOS_MBR_BIN) $(KERNEL_BIOS_BIN) $(KERNEL_RISCV_BIN) $(BIOS_DISK_IMG)
