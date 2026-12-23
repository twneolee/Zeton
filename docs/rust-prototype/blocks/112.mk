# ==============================================================================
# ZeroN OS (jarvis) — 三架構大一統、InitRD 自動打包與全生態建置腳本
# 支援平台: x86_64 (首發 / 含 Legacy BIOS & Multiboot2) | ARM64 | RISC-V 64
# ==============================================================================

TARGET_X86   = x86_64-unknown-none
TARGET_ARM   = aarch64-unknown-none
TARGET_RISCV = riscv64gc-unknown-none-elf

BUILD_DIR    = target

# 各架構微核心產出路徑
KERNEL_X86_ELF   = $(BUILD_DIR)/$(TARGET_X86)/release/zeron-kernel
KERNEL_ARM_ELF   = $(BUILD_DIR)/$(TARGET_ARM)/release/zeron-kernel
KERNEL_RISCV_ELF = $(BUILD_DIR)/$(TARGET_RISCV)/release/zeron-kernel
KERNEL_RISCV_BIN = $(BUILD_DIR)/zeron-kernel-riscv64.bin

# 各架構 User Space 服務與 InitRD 打包映像路徑
ZINIT_X86_ELF    = $(BUILD_DIR)/$(TARGET_X86)/release/z-init
SHIM_X86_ELF     = $(BUILD_DIR)/$(TARGET_X86)/release/z-linux-shim
INITRD_X86_IMG   = $(BUILD_DIR)/initrd-x86_64.zimg

ZINIT_ARM_ELF    = $(BUILD_DIR)/$(TARGET_ARM)/release/z-init
SHIM_ARM_ELF     = $(BUILD_DIR)/$(TARGET_ARM)/release/z-linux-shim
INITRD_ARM_IMG   = $(BUILD_DIR)/initrd-aarch64.zimg

ZINIT_RISCV_ELF  = $(BUILD_DIR)/$(TARGET_RISCV)/release/z-init
SHIM_RISCV_ELF   = $(BUILD_DIR)/$(TARGET_RISCV)/release/z-linux-shim
INITRD_RISCV_IMG = $(BUILD_DIR)/initrd-riscv64.zimg

# Legacy BIOS 相關路徑
KERNEL_BIOS_BIN  = $(BUILD_DIR)/zeron-kernel-bios.bin
BIOS_MBR_SRC     = kernel/src/arch/x86_64/bios_stage1.S
BIOS_MBR_OBJ     = $(BUILD_DIR)/bios_stage1.o
BIOS_MBR_BIN     = $(BUILD_DIR)/bios_stage1.bin
BIOS_DISK_IMG    = $(BUILD_DIR)/zeron-bios.img

# 共用 User Space 服務與核心庫清單
USER_CRATES = -p z-init -p z-linux-shim
LIB_CRATES  = -p zeron-syscall -p zeron-scxml -p zeron-tensor-ring

.PHONY: all setup-targets tools build-x86 build-arm64 build-riscv64 build-all-arch \
        pack-initrd-x86 pack-initrd-arm64 pack-initrd-riscv64 \
        bios-img run-x86 run-x86-gui run-bios-gui run-arm64 run-riscv64 test-scxml clean

all: tools build-all-arch

# 0. 一鍵安裝三大 64 位元裸機編譯目標
setup-targets:
	rustup target add $(TARGET_X86) $(TARGET_ARM) $(TARGET_RISCV)

# 1. 編譯開發機 CLI 工具鏈 (zeron-scxmlc 轉換器 & zeron-scdb 除錯器)
tools:
	cargo build --release -p zeron-scxmlc -p zeron-scdb

# 2. 建置第一階段首發架構：x86_64
build-x86:
	cargo check --release --target $(TARGET_X86) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" \
		cargo build --release --target $(TARGET_X86) -p zeron-kernel
	cargo build --release --target $(TARGET_X86) $(USER_CRATES)

# 3. 建置第二階段架構：ARM64 (aarch64)
build-arm64:
	cargo check --release --target $(TARGET_ARM) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld" \
		cargo build --release --target $(TARGET_ARM) -p zeron-kernel
	cargo build --release --target $(TARGET_ARM) $(USER_CRATES)

# 4. 建置第三階段架構：RISC-V 64 (riscv64gc)
build-riscv64:
	cargo check --release --target $(TARGET_RISCV) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker.ld" \
		cargo build --release --target $(TARGET_RISCV) -p zeron-kernel
	rust-objcopy --strip-all $(KERNEL_RISCV_ELF) -O binary $(KERNEL_RISCV_BIN)
	cargo build --release --target $(TARGET_RISCV) $(USER_CRATES)

# 5. 自動打包各平台 InitRD 映像 (.zimg)
pack-initrd-x86: build-x86
	python3 tools/pack_initrd.py $(INITRD_X86_IMG) \
		z-init:$(ZINIT_X86_ELF) \
		z-linux-shim:$(SHIM_X86_ELF)

pack-initrd-arm64: build-arm64
	python3 tools/pack_initrd.py $(INITRD_ARM_IMG) \
		z-init:$(ZINIT_ARM_ELF) \
		z-linux-shim:$(SHIM_ARM_ELF)

pack-initrd-riscv64: build-riscv64
	python3 tools/pack_initrd.py $(INITRD_RISCV_IMG) \
		z-init:$(ZINIT_RISCV_ELF) \
		z-linux-shim:$(SHIM_RISCV_ELF)

# 6. 三架構大一統同步驗證（含所有 InitRD 映像打包！）
build-all-arch: pack-initrd-x86 pack-initrd-arm64 pack-initrd-riscv64
	@echo "=================================================================="
	@echo "  ✅ 三大 64 位元架構 (x86_64 / ARM64 / RISC-V 64) 全部打包完成！"
	@echo "=================================================================="

# 7. 建置 Legacy BIOS 512B MBR 與開機硬碟映像 (內含微核心 + InitRD)
bios-img: pack-initrd-x86
	@mkdir -p $(BUILD_DIR)
	as --32 $(BIOS_MBR_SRC) -o $(BIOS_MBR_OBJ)
	ld -m elf_i386 -Ttext 0x7C00 --oformat binary $(BIOS_MBR_OBJ) -o $(BIOS_MBR_BIN)
	@test $$(wc -c < $(BIOS_MBR_BIN)) -eq 512 || (echo "[錯誤] MBR 必須精確為 512 Bytes！" && exit 1)
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_bios.ld" \
		cargo build --release --target $(TARGET_X86) -p zeron-kernel
	rust-objcopy --strip-all $(KERNEL_X86_ELF) -O binary $(KERNEL_BIOS_BIN)
	cat $(BIOS_MBR_BIN) $(KERNEL_BIOS_BIN) $(INITRD_X86_IMG) > $(BIOS_DISK_IMG)
	truncate -s 16M $(BIOS_DISK_IMG)

# 8. 一鍵啟動 x86_64 QEMU 圖形視窗（自動打包 InitRD 並拉起 z-init 視覺化儀表板 + 3D 視口！）
run-x86-gui: pack-initrd-x86
	qemu-system-x86_64 \
		-m 512M \
		-vga std \
		-serial stdio \
		-kernel $(KERNEL_X86_ELF) \
		-initrd $(INITRD_X86_IMG)

run-x86: pack-initrd-x86
	qemu-system-x86_64 \
		-m 512M \
		-nographic \
		-serial mon:stdio \
		-kernel $(KERNEL_X86_ELF) \
		-initrd $(INITRD_X86_IMG)

run-bios-gui: bios-img
	qemu-system-x86_64 \
		-m 512M \
		-vga std \
		-serial stdio \
		-drive format=raw,file=$(BIOS_DISK_IMG)

run-arm64: pack-initrd-arm64
	qemu-system-aarch64 \
		-machine virt \
		-cpu cortex-a72 \
		-m 512M \
		-nographic \
		-kernel $(KERNEL_ARM_ELF) \
		-initrd $(INITRD_ARM_IMG)

run-riscv64: pack-initrd-riscv64
	qemu-system-riscv64 \
		-machine virt \
		-m 512M \
		-nographic \
		-bios default \
		-kernel $(KERNEL_RISCV_BIN) \
		-initrd $(INITRD_RISCV_IMG)

# 9. 測試獨立 SCXML 轉換與熱替換驗證管線
test-scxml: tools
	./target/release/zeron-scxmlc compile \
		--input servers/z-init/z_init.scxml \
		--symbols servers/z-init/z_init.actions.json \
		--output target/z_init_override.scbin
	./target/release/zeron-scxmlc inspect target/z_init_override.scbin

clean:
	cargo clean
	rm -f $(BIOS_MBR_OBJ) $(BIOS_MBR_BIN) $(KERNEL_BIOS_BIN) $(KERNEL_RISCV_BIN) \
	      $(BIOS_DISK_IMG) $(INITRD_X86_IMG) $(INITRD_ARM_IMG) $(INITRD_RISCV_IMG)
