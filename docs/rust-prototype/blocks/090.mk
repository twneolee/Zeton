# 三大目標架構定義
TARGET_X86   = x86_64-unknown-none
TARGET_ARM   = aarch64-unknown-none
TARGET_RISCV = riscv64gc-unknown-none-elf

BUILD_DIR    = target
ELF_X86      = $(BUILD_DIR)/$(TARGET_X86)/release/zeron-kernel
ELF_ARM      = $(BUILD_DIR)/$(TARGET_ARM)/release/zeron-kernel
ELF_RISCV    = $(BUILD_DIR)/$(TARGET_RISCV)/release/zeron-kernel
BIN_RISCV    = $(BUILD_DIR)/zeron-kernel-riscv64.bin

.PHONY: build-all-arch run-x86 run-arm64 run-riscv64

# 一鍵同時編譯驗證 x86_64 + ARM64 + RISC-V 64 三大架構微核心！
build-all-arch:
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" \
		cargo build --release --target $(TARGET_X86) -p zeron-kernel
	RUSTFLAGS="-C link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld" \
		cargo build --release --target $(TARGET_ARM) -p zeron-kernel
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker.ld" \
		cargo build --release --target $(TARGET_RISCV) -p zeron-kernel
	rust-objcopy --strip-all $(ELF_RISCV) -O binary $(BIN_RISCV)
	@echo "✅ 三大 64 位元架構 (x86_64 / ARM64 / RISC-V 64) 全部編譯成功！"

run-x86:
	qemu-system-x86_64 -m 512M -vga std -serial stdio -kernel $(ELF_X86)

run-arm64:
	qemu-system-aarch64 -machine virt -cpu cortex-a72 -m 512M -nographic -kernel $(ELF_ARM)

run-riscv64:
	qemu-system-riscv64 -machine virt -m 512M -nographic -bios default -kernel $(BIN_RISCV)
