# riscv64

- `entry.S` — 設定 gp / sp，`kmain(a0 = BootInfo*)`
- `arch.cpp` — 16550 UART（MMIO `0x10000000`）早期主控台
- `linker.ld` — 載入位址 `0x80200000`（前 2 MiB 留給 OpenSBI）

編譯為 `rv64im` / `lp64`（不用 A、C 擴充），可直接在 NovaOS 模擬器（`emulator/`）與 QEMU `virt` 上執行。
目前只在 Machine mode 下測試；開機資訊由模擬器的 NovaOS 開機協定準備（見 `emulator/web/js/core/boot-novaos.js`）。
