TARGET_X86   = x86_64-unknown-none
TARGET_ARM   = aarch64-unknown-none
TARGET_RISCV = riscv64gc-unknown-none-elf
BUILD_DIR    = target

.PHONY: pack-initrd-x86 run-x86-smp pack-initrd-arm64 run-arm64 pack-initrd-riscv64 run-riscv64

pack-initrd-x86:
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" cargo build --release --target $(TARGET_X86) -p zeron-kernel
	RUSTFLAGS="-C link-arg=-Tservers/user_x86_64.ld" cargo build --release --target $(TARGET_X86) -p z-init -p z-npud -p z-agentd -p z-shell
	python3 tools/pack_initrd.py $(BUILD_DIR)/initrd-x86_64.zimg \
	    z-init:$(BUILD_DIR)/$(TARGET_X86)/release/z-init \
	    z-npud:$(BUILD_DIR)/$(TARGET_X86)/release/z-npud \
	    z-agentd:$(BUILD_DIR)/$(TARGET_X86)/release/z-agentd \
	    z-shell:$(BUILD_DIR)/$(TARGET_X86)/release/z-shell

run-x86-smp: pack-initrd-x86
	qemu-system-x86_64 -smp 2 -m 512M -nographic -serial mon:stdio \
	    -kernel $(BUILD_DIR)/$(TARGET_X86)/release/zeron-kernel \
	    -initrd $(BUILD_DIR)/initrd-x86_64.zimg

pack-initrd-arm64:
	RUSTFLAGS="-C link-arg=-Tkernel/src/arch/aarch64/linker_aarch64.ld" cargo build --release --target $(TARGET_ARM) -p zeron-kernel
	RUSTFLAGS="-C link-arg=-Tservers/user_aarch64.ld" cargo build --release --target $(TARGET_ARM) -p z-init -p z-npud -p z-agentd -p z-shell
	python3 tools/pack_initrd.py $(BUILD_DIR)/initrd-arm64.zimg \
	    z-init:$(BUILD_DIR)/$(TARGET_ARM)/release/z-init \
	    z-npud:$(BUILD_DIR)/$(TARGET_ARM)/release/z-npud \
	    z-agentd:$(BUILD_DIR)/$(TARGET_ARM)/release/z-agentd \
	    z-shell:$(BUILD_DIR)/$(TARGET_ARM)/release/z-shell

run-arm64: pack-initrd-arm64
	qemu-system-aarch64 -machine virt -cpu cortex-a72 -m 512M -nographic \
	    -kernel $(BUILD_DIR)/$(TARGET_ARM)/release/zeron-kernel \
	    -device loader,file=$(BUILD_DIR)/initrd-arm64.zimg,addr=0x48000000

pack-initrd-riscv64:
	RUSTFLAGS="-C link-arg=-Tkernel/src/linker.ld" cargo build --release --target $(TARGET_RISCV) -p zeron-kernel
	RUSTFLAGS="-C link-arg=-Tservers/user_riscv64.ld" cargo build --release --target $(TARGET_RISCV) -p z-init -p z-npud -p z-agentd -p z-shell
	python3 tools/pack_initrd.py $(BUILD_DIR)/initrd-riscv64.zimg \
	    z-init:$(BUILD_DIR)/$(TARGET_RISCV)/release/z-init \
	    z-npud:$(BUILD_DIR)/$(TARGET_RISCV)/release/z-npud \
	    z-agentd:$(BUILD_DIR)/$(TARGET_RISCV)/release/z-agentd \
	    z-shell:$(BUILD_DIR)/$(TARGET_RISCV)/release/z-shell

run-riscv64: pack-initrd-riscv64
	qemu-system-riscv64 -machine virt -m 512M -nographic -bios default \
	    -kernel $(BUILD_DIR)/$(TARGET_RISCV)/release/zeron-kernel \
	    -device loader,file=$(BUILD_DIR)/initrd-riscv64.zimg,addr=0x88000000
