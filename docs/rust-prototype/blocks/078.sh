# 1. 將 512B 的 MBR 與編譯好的核心二進位檔拼接成完整硬碟映像
cat bios_stage1.bin zeron-kernel.bin > zeron-bios.img
truncate -s 10M zeron-bios.img

# 2. 從傳統 Legacy BIOS 硬碟模式啟動 QEMU 圖形視窗
qemu-system-x86_64 -m 512M -vga std -serial stdio -drive format=raw,file=zeron-bios.img
