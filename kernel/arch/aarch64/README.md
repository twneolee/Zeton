# aarch64

- `entry.S` — 設定 SP、安裝例外向量表（VBAR_EL1）、`kmain(x0 = BootInfo*)`；從 EL2 進入時先降到 EL1
- `arch.cpp` — PL011 UART 早期主控台（MMIO `0x09000000`）；同步例外印出 ESR／ELR／FAR 後停住
- `linker.ld` — 載入位址 `0x40200000`（RAM 起點 `0x40000000` 後 2 MiB）

編譯為 `-mgeneral-regs-only -mstrict-align`：kernel 不用 FP/SIMD；MMU 關閉時記憶體是 Device 型別，不能非對齊存取。
在 Wuji 模擬器的「ARM64（virt）」平台上執行：開機資訊（BootInfo）由模擬器的 Wuji 開機協定準備（見 `emulator/web/js/core/boot-wuji.js`）。
QEMU `-kernel` 直接開會失敗：那時 x0 是 DTB 不是 BootInfo，kernel 會拒絕。要在 QEMU／實機上開，需要之後的 UEFI loader `BOOTAA64.EFI`
（`boot/uefi` 以 `--target=aarch64-unknown-windows` 編譯）。
