# 啟動 QEMU 圖形視窗模式 (顯示 z-init 視覺化儀表板 + z-tensor-pool 3D 旋轉方塊)
run-gui: kernel
	qemu-system-x86_64 \
		-m 512M \
		-vga std \
		-serial stdio \
		-kernel $(KERNEL_ELF)
