# aarch64

- `entry.S` — 從 EL2 進入時先降到 EL1；建暫時頁表、開 MMU、跳到高位址、安裝例外向量表，再進 `kmain`。頁表寫在 cache 關著的時候，開 MMU 前要 `dc ivac`（模擬器測不出來）
- `arch.cpp` — PL011 UART 早期主控台（MMIO `0x09000000`）；例外、中斷交給 `core/trap.cpp`；`irq.cpp` 是 GICv2／v3 和虛擬計時器
- `linker.ld` — 執行位址 `0xFFFF_FFFF_8020_0000`；載入位址 `0x40200000`（RAM 起點 `0x40000000` 後 2 MiB）

編譯為 `-mgeneral-regs-only -mstrict-align`：kernel 不用 FP/SIMD；MMU 關閉時記憶體是 Device 型別，不能非對齊存取。
在 Zeton 模擬器的「ARM64（virt）」平台上執行：開機資訊（BootInfo）由模擬器的 Zeton 開機協定準備（見 `emulator/web/js/core/boot-zeton.js`）。
QEMU `-kernel` 直接開會失敗：那時 x0 是 DTB 不是 BootInfo，kernel 會拒絕。QEMU／實機請用 UEFI loader `BOOTAA64.EFI`
（`build/aarch64/esp`，`scripts/run-qemu.ps1 -Arch aarch64`）：loader 關掉 MMU／cache 後以 `x0 = BootInfo*` 跳進來。
