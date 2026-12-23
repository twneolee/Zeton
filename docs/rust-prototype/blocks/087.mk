ARM64_TARGET = aarch64-unknown-none
KERNEL_ARM64_ELF = $(BUILD_DIR)/$(ARM64_TARGET)/release/zeron-kernel

build-arm64:
	rustup target add $(ARM64_TARGET)
	RUSTFLAGS="-C link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld" \
		cargo build --release --target $(ARM64_TARGET) -p zeron-kernel

run-arm64: build-arm64
	qemu-system-aarch64 \
		-machine virt \
		-cpu cortex-a72 \
		-m 512M \
		-nographic \
		-kernel $(KERNEL_ARM64_ELF)
