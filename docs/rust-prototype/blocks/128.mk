# ==============================================================================
# ZeroN OS (jarvis) — 三架構大一統、自動化整合測試與全生態建置腳本
# ==============================================================================

TARGET_X86   = x86_64-unknown-none
TARGET_ARM   = aarch64-unknown-none
TARGET_RISCV = riscv64gc-unknown-none-elf

BUILD_DIR    = target

KERNEL_X86_ELF   = $(BUILD_DIR)/$(TARGET_X86)/release/zeron-kernel
KERNEL_ARM_ELF   = $(BUILD_DIR)/$(TARGET_ARM)/release/zeron-kernel
KERNEL_RISCV_ELF = $(BUILD_DIR)/$(TARGET_RISCV)/release/zeron-kernel
KERNEL_RISCV_BIN = $(BUILD_DIR)/zeron-kernel-riscv64.bin

INITRD_X86_IMG   = $(BUILD_DIR)/initrd-x86_64.zimg
INITRD_ARM_IMG   = $(BUILD_DIR)/initrd-aarch64.zimg
INITRD_RISCV_IMG = $(BUILD_DIR)/initrd-riscv64.zimg

KERNEL_BIOS_BIN  = $(BUILD_DIR)/zeron-kernel-bios.bin
BIOS_MBR_SRC     = kernel/src/arch/x86_64/bios_stage1.S
BIOS_MBR_OBJ     = $(BUILD_DIR)/bios_stage1.o
BIOS_MBR_BIN     = $(BUILD_DIR)/bios_stage1.bin
BIOS_DISK_IMG    = $(BUILD_DIR)/zeron-bios.img

USER_CRATES = -p z-init -p z-npud -p z-agentd -p z-linux-shim
LIB_CRATES  = -p zeron-syscall -p zeron-scxml -p zeron-tensor-ring

.PHONY: all setup-targets tools test-e2e test-scxml build-x86 build-arm64 build-riscv64 \
        pack-initrd-x86 pack-initrd-arm64 pack-initrd-riscv64 build-all-arch bios-img \
        ci-local run-x86 run-x86-gui run-bios-gui run-arm64 run-riscv64 clean

all: ci-local

setup-targets:
	rustup target add $(TARGET_X86) $(TARGET_ARM) $(TARGET_RISCV)

tools:
	cargo build --release -p zeron-scxmlc -p zeron-scdb

# 1. 執行本機端到端 AI 神經反射弧與 SCXML 語意斷點整合測試
test-e2e:
	cargo run --release -p zeron-e2e-sim

# 2. 驗證 SCXML 獨立轉換與熱替換 CRC32 校驗管線
test-scxml: tools
	./target/release/zeron-scxmlc compile \
		--input servers/z-init/z_init.scxml \
		--symbols servers/z-init/z_init.actions.json \
		--output target/z_init_override.scbin
	./target/release/zeron-scxmlc inspect target/z_init_override.scbin

# 3. 三架構裸機微核心與 User Space 服務編譯
build-x86:
	cargo check --release --target $(TARGET_X86) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" \
		cargo build --release --target $(TARGET_X86) -p zeron-kernel
	cargo build --release --target $(TARGET_X86) $(USER_CRATES)

build-arm64:
	cargo check --release --target $(TARGET_ARM) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld" \
		cargo build --release --target $(TARGET_ARM) -p zeron-kernel
	cargo build --release --target $(TARGET_ARM) $(USER_CRATES)

build-riscv64:
	cargo check --release --target $(TARGET_RISCV) $(LIB_CRATES)
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker.ld" \
		cargo build --release --target $(TARGET_RISCV) -p zeron-kernel
	rust-objcopy --strip-all $(KERNEL_RISCV_ELF) -O binary $(KERNEL_RISCV_BIN)
	cargo build --release --target $(TARGET_RISCV) $(USER_CRATES)

# 4. 自動打包三平台 InitRD 映像 (.zimg)
pack-initrd-x86: build-x86
	python3 tools/pack_initrd.py $(INITRD_X86_IMG) \
		z-init:$(BUILD_DIR)/$(TARGET_X86)/release/z-init \
		z-npud:$(BUILD_DIR)/$(TARGET_X86)/release/z-npud \
		z-agentd:$(BUILD_DIR)/$(TARGET_X86)/release/z-agentd \
		z-linux-shim:$(BUILD_DIR)/$(TARGET_X86)/release/z-linux-shim

pack-initrd-arm64: build-arm64
	python3 tools/pack_initrd.py $(INITRD_ARM_IMG) \
		z-init:$(BUILD_DIR)/$(TARGET_ARM)/release/z-init \
		z-npud:$(BUILD_DIR)/$(TARGET_ARM)/release/z-npud \
		z-agentd:$(BUILD_DIR)/$(TARGET_ARM)/release/z-agentd \
		z-linux-shim:$(BUILD_DIR)/$(TARGET_ARM)/release/z-linux-shim

pack-initrd-riscv64: build-riscv64
	python3 tools/pack_initrd.py $(INITRD_RISCV_IMG) \
		z-init:$(BUILD_DIR)/$(TARGET_RISCV)/release/z-init \
		z-npud:$(BUILD_DIR)/$(TARGET_RISCV)/release/z-npud \
		z-agentd:$(BUILD_DIR)/$(TARGET_RISCV)/release/z-agentd \
		z-linux-shim:$(BUILD_DIR)/$(TARGET_RISCV)/release/z-linux-shim

build-all-arch: pack-initrd-x86 pack-initrd-arm64 pack-initrd-riscv64

# 5. Legacy BIOS 512B MBR 與開機硬碟映像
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

# 6. 本機與 CI 完整回歸驗證總關卡
ci-local: test-e2e test-scxml build-all-arch bios-img
	@echo "=================================================================="
	@echo "  🎉 ZeroN OS 全系統 CI 驗證全數通過 (E2E + SCXML + 三架構 + BIOS)!"
	@echo "=================================================================="

# 7. 各平台 QEMU 啟動指令
run-x86: pack-initrd-x86
	qemu-system-x86_64 -m 512M -nographic -serial mon:stdio -kernel $(KERNEL_X86_ELF) -initrd $(INITRD_X86_IMG)

run-x86-gui: pack-initrd-x86
	qemu-system-x86_64 -m 512M -vga std -serial stdio -kernel $(KERNEL_X86_ELF) -initrd $(INITRD_X86_IMG)

run-bios-gui: bios-img
	qemu-system-x86_64 -m 512M -vga std -serial stdio -drive format=raw,file=$(BIOS_DISK_IMG)

run-arm64: pack-initrd-arm64
	qemu-system-aarch64 -machine virt -cpu cortex-a72 -m 512M -nographic -kernel $(KERNEL_ARM_ELF) -initrd $(INITRD_ARM_IMG)

run-riscv64: pack-initrd-riscv64
	qemu-system-riscv64 -machine virt -m 512M -nographic -bios default -kernel $(KERNEL_RISCV_BIN) -initrd $(INITRD_RISCV_IMG)

clean:
	cargo clean
	rm -f $(BIOS_MBR_OBJ) $(BIOS_MBR_BIN) $(KERNEL_BIOS_BIN) $(KERNEL_RISCV_BIN) \
	      $(BIOS_DISK_IMG) $(INITRD_X86_IMG) $(INITRD_ARM_IMG) $(INITRD_RISCV_IMG)
