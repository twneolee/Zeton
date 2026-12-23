# riscv64

- `entry.S` — 建暫時頁表（Sv39）、寫 `satp`、跳到高位址，設定 gp／sp／stvec 後進 `kmain`
- `arch.cpp` — 早期主控台：16550 UART（位址由 `BootInfo.platform` 給），沒有時經 SBI 輸出
- `irq.cpp` — PLIC（S-mode）、SBI 計時器
- `linker.ld` — 執行位址 `0xFFFF_FFFF_8020_0000`；載入位址 `0x80200000`（前 2 MiB 留給 OpenSBI）

編譯為 `rv64im` / `lp64`（不用 A、C 擴充），可直接在 Zeton 模擬器（`emulator/`）與 QEMU `virt` 上執行。
模擬器和實機一樣從 S-mode 開始（內建 SBI），開機資訊由模擬器的 Zeton 開機協定準備（見 `emulator/web/js/core/boot-zeton.js`）。
QEMU／實機走 UEFI：`BOOTRISCV64.EFI`（`build/riscv64/esp`）在 S-mode 交接（`satp = 0`、`a0 = BootInfo*`），kernel 目前不用 M-mode 專屬的 CSR。
