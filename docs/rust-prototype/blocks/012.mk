TARGET = riscv64gc-unknown-none-elf
KERNEL_ELF = kernel/target/$(TARGET)/release/zeron-kernel
KERNEL_BIN = zeron-kernel.bin

.PHONY: all build run debug clean

all: build

build:
	cd kernel && cargo build --release --target $(TARGET)
	rust-objcopy --strip-all $(KERNEL_ELF) -O binary $(KERNEL_BIN)

run: build
	qemu-system-riscv64 \
		-machine virt \
		-nographic \
		-bios default \
		-kernel $(KERNEL_BIN)

# 啟動 QEMU 並暫停在第一條指令，等待 GDB 連線除錯 (port 1234)
debug: build
	qemu-system-riscv64 \
		-machine virt \
		-nographic \
		-bios default \
		-kernel $(KERNEL_BIN) \
		-s -S

clean:
	cd kernel && cargo clean
	rm -f $(KERNEL_BIN)
