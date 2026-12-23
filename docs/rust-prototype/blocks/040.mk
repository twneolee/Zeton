TARGET = x86_64-unknown-none
KERNEL_ELF = kernel/target/$(TARGET)/release/zeron-kernel

.PHONY: build run debug clean

build:
	cd kernel && cargo build --release --target $(TARGET)

run: build
	qemu-system-x86_64 \
		-m 512M \
		-nographic \
		-serial mon:stdio \
		-kernel $(KERNEL_ELF)

debug: build
	qemu-system-x86_64 \
		-m 512M \
		-nographic \
		-serial mon:stdio \
		-kernel $(KERNEL_ELF) \
		-s -S

clean:
	cd kernel && cargo clean
