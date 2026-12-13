# aarch64（規劃中）

需要實作：
- `entry.S` — 設定 SP、清 BSS、跳到 `kmain(x0 = BootInfo*)`
- `arch.cpp` — PL011 UART 早期主控台（QEMU `virt`：0x09000000）
- `linker.ld` — 載入位址依平台決定（QEMU virt RAM 起點 0x40000000）
- UEFI loader 以 `--target=aarch64-unknown-windows` 產生 `BOOTAA64.EFI`
