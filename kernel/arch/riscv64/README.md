# riscv64

- `entry.S` — 設定 gp / sp，`kmain(a0 = BootInfo*)`
- `arch.cpp` — 16550 UART（MMIO `0x10000000`）早期主控台
- `linker.ld` — 載入位址 `0x80200000`（前 2 MiB 留給 OpenSBI）

編譯為 `rv64im` / `lp64`（不用 A、C 擴充），可直接在 Zeton 模擬器（`emulator/`）與 QEMU `virt` 上執行。
模擬器上是 Machine mode，開機資訊由模擬器的 Zeton 開機協定準備（見 `emulator/web/js/core/boot-zeton.js`）。
QEMU／實機走 UEFI：`BOOTRISCV64.EFI`（`build/riscv64/esp`）在 S-mode 交接（`satp = 0`、`a0 = BootInfo*`），kernel 目前不用 M-mode 專屬的 CSR。
