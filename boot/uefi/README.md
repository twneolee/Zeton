# Zeton UEFI Loader（無極開機程式）

UEFI 應用程式：從 ESP 載入 Zeton kernel 與開機模組，畫開機畫面，ExitBootServices 後交給 kernel。
三個架構同一份程式：

| 架構 | 檔名 | 怎麼產生 | 交給 kernel 時 |
|---|---|---|---|
| x86_64 | `EFI\BOOT\BOOTX64.EFI` | clang `x86_64-unknown-windows` + lld-link | 長模式、identity map、`cli`，SysV ABI：`rdi = BootInfo*` |
| aarch64 | `EFI\BOOT\BOOTAA64.EFI` | clang `aarch64-unknown-windows` + lld-link | D-cache 寫回、**關 MMU 與 cache**、中斷遮罩，`x0 = BootInfo*`（EL1 或 EL2；EL2 時 kernel 自己降到 EL1） |
| riscv64 | `EFI\BOOT\BOOTRISCV64.EFI` | clang `riscv64-unknown-elf -fpie` + ld.lld → `tools/elf2efi` | S-mode、`satp = 0`、SIE 關閉、`fence.i`，`a0 = BootInfo*`、`a1 = 0` |

lld-link 不支援 RISC-V 的 PE/COFF，所以 riscv64 先連結成 PIE ELF（`efi-riscv64.ld`），
再由 `tools/elf2efi`（zeton-elf2efi）把 `R_RISCV_RELATIVE` 轉成 PE 的 DIR64 重定位。

## 開機流程由 SCXML 驅動

流程是 `boot/scxml/loader.scxml`（建置時內嵌進 EFI 檔）：

```
banner → graphics → acpi → load_kernel → load_modules → exit_boot_services → handoff
           │ error.gop（繼續文字模式）      │ error.*             │ error.mapkey → 重試
                                           └──────── error.* ──────┴──→ failed
```

- 每個 atomic state 對應 `main.cpp` 的一個動作（`kActions`），動作做完送出事件（`done`、`error.gop`、
  `error.kernel.missing|format|arch|alloc|read`、`error.mapkey`、`error.exit`），狀態圖決定下一步。
- **ESP 上有 `\Zeton\loader.scxml` 時用它**（讀不懂就退回內嵌版本並記在日誌）：改開機流程不用重新編譯 loader。
  - 自己加的 state 沒有內建動作時直接送 `done`，可以用 `<log label expr>` 印訊息。
  - 名稱以 `fail` 開頭的 final 是失敗終點（畫面顯示 BOOT FAILED、停機）；其他 final 表示交給 kernel。
  - 例：把 `graphics` 的 `error.gop` 改指向 `failed`，就變成「沒有顯示卡不開機」。
- SCXML 直譯器就是 kernel 用的 `libs/scxml`（與模擬器 JS 版逐行一致）。

## 開機畫面（`splash.cpp`）

GOP 可用（32 位元 RGBX／BGRX）時畫圖形畫面，之後日誌改寫序列埠（`EFI_SERIAL_IO_PROTOCOL`），
免得 ConOut 的文字蓋在畫面上；沒有 GOP 就維持文字主控台。

- 無極（外圈的空圓）生太極（陰陽圖），4×4 超取樣反鋸齒，全部整數運算（riscv64 版沒有浮點）
- 「無極」標題、流程列：`loader.scxml` 的每個 state 一個節點，目前的 state 名稱與最後一行日誌顯示在下方
- 失敗時節點變紅、顯示原因；最下面是捲動日誌、右下角版本與架構
- 字型點陣在 `font.h`（`tools/gen_font.py` 產生：DejaVu Sans Mono、Noto Serif CJK TC Bold 的「無極」）

## 開機管理程式（`bootmgr.cpp` → `\EFI\Zeton\bootmgr.efi`）

選單式的 UEFI 開機管理程式，流程由 `boot/scxml/bootmgr.scxml` 驅動（ESP 上的 `\EFI\Zeton\bootmgr.scxml` 優先）：

```
banner → graphics → scan → menu → start
                     │       │      └─ error.load／error.start：那一項標 [failed]，回 menu
                     └───────┴─ error.none：找不到能開的、或全部失敗 → failed（停機）
```

- scan：所有有檔案系統的分割區（開機的那顆排第一）——Zeton（`\EFI\BOOT\BOOT<ARCH>.EFI`＋`\Zeton\kernel.elf`）、
  Windows（`\EFI\Microsoft\Boot\bootmgfw.efi`）、Linux（`\EFI\<名稱>\shim<arch>.efi`／`grub<arch>.efi`）、其他 `BOOT<ARCH>.EFI`；
  不列自己（`LoadedImage.FilePath`），最多 12 項
- menu：畫在開機畫面上（文字模式印在主控台）；方向鍵、1–9、Enter。沒人按鍵就倒數 3 秒開第一個沒失敗的
  （失敗回來後也一樣，無人值守時會一個一個試）
- start：裝置路徑＋檔案路徑節點 → `LoadImage` → `StartImage`；子程式回來就算失敗
- DUET（BIOS 機器）：`tools/mkdisk --duet` 把它放到 `\EFI\OC\OpenCore.efi`，DUET 的 BDS 開起來先出這個選單

## 記憶體與 BootInfo

- kernel：依 `p_paddr` 一次配置（`AllocateAddress`）。位址（x86_64 `0x200000`、aarch64 `0x4020_0000`、riscv64 `0x8020_0000`）
  被韌體佔用時改放任一塊 2 MiB 對齊的記憶體，進入點跟著位移，實際位置寫在 `BootInfo.kernel_phys`；
  執行位址和載入位址相同的 ELF 不能搬，失敗訊息會寫出範圍
- BootInfo 與開機模組用 OS loader 自訂的記憶體種類 `0x80000057`，記憶體地圖上轉成 `MemoryType::BootModules`
  （kernel 會一直用到，不能當成可回收）；相鄰同種類的區塊合併
- `BootInfo` 是 version 2（kernel 只收 2）：多了 `dtb`、`kernel_phys`、`flags`、`platform`，開機檔上限 64 個
- `platform`（主控台、中斷控制器、計時器）由 `platform.cpp` 解析：ACPI 優先，DTB 補缺的；真韌體的測試是 `scripts/test-qemu.sh`

## 檔案

```
main.cpp        loader：efi_main、各 state 的動作、狀態圖驅動
bootmgr.cpp     開機管理程式（bootmgr.efi）
console.cpp     日誌（序列埠／ConOut／開機畫面）
splash.cpp      圖形開機畫面          font.h  點陣字（產生的）    icon.h  無極圖示（kernel 的日誌畫面也用）
arch_x86_64.cpp arch_aarch64.S arch_riscv64.S   各架構交接 zeton_loader_handoff
rt.cpp          memset／memcpy／memmove（freestanding）
efi.h elf64.h loader.h          定義
efi-riscv64.ld  riscv64 連結腳本（給 elf2efi）
test/host/      主機端測試（假的 UEFI 韌體）
tools/gen_font.py
```

## 測試

1. **主機端**（`test/host/run.sh`）：用主機 clang 把 loader 的程式和一個假的 UEFI 韌體編在一起，三個架構的設定、
   28 個情境：正常開機（三種解析度、RGB／BGR）、文字模式、map key 失效重試／放棄、沒有 kernel、別的架構的 kernel、
   ESP 上的 loader.scxml（多加 state、壞掉的檔案、改成沒有 GOP 就失敗、少了錯誤轉移）。
   檢查 kernel 每個 segment 的內容與 .bss、模組內容、記憶體地圖種類、交接範圍，開機畫面存成 PNG。
   開機管理程式另外 13 個情境（共 41 個）：預設倒數、方向鍵、數字鍵、StartImage 失敗改開下一個、文字模式、全部失敗、
   什麼都沒有、第二顆磁碟、不列自己、ESP 上的 bootmgr.scxml、三架構；選單存成 `bootmgr-menu.png`。
   ```sh
   bash scripts/build.sh x86_64 && bash scripts/build.sh aarch64 && bash scripts/build.sh riscv64
   bash boot/uefi/test/host/run.sh            # PNG 在 /tmp/zeton-loader-test
   ```
2. **模擬器的真 CPU**（`emulator/tests/zeton-uefi.test.mjs` + `uefi-sim.mjs` 迷你 UEFI）：
   BOOTAA64.EFI、BOOTRISCV64.EFI 的機器碼直接在 ARM64／RISC-V 核心上跑（PE 載入與重定位、開機畫面畫進真的
   framebuffer、ExitBootServices、交接程式；aarch64 先開 MMU 再看 loader 有沒有關掉），之後 kernel 用 loader 準備的
   BootInfo 開到 idle。
   ```sh
   cd emulator && node --test tests/zeton-uefi.test.mjs      # ZETON_UEFI_PNG=<目錄> 另存開機畫面
   cd emulator && node --test tests/zeton-bootmgr.test.mjs   # bootmgr.efi → StartImage loader → kernel（迷你 UEFI 有 LoadImage／StartImage）
   ```
3. **只有 BIOS 的機器（含模擬器的 PC 平台）**：`scripts/mkdisk-duet.sh`（Windows：`mkdisk-duet.ps1`）
   下載 OpenCore 發行包，用其中的 OpenDuet（`Utilities/LegacyBoot` 的 boot0、boot1f32、bootx64）
   加上 `build/x86_64/esp` 做成 `build/x86_64/zeton-duet.img`（`tools/mkdisk`）：
   BIOS → boot0 → boot1f32 → DUET（在 BIOS 上建出 UEFI 環境）→ BDS → `\EFI\OC\OpenCore.efi`（就是 BOOTX64.EFI）。
   映像的結構有測試（`node --test tools/mkdisk`），但 OpenDuet 實際開機還沒試過。
4. **QEMU**：`scripts/run-qemu.ps1 -Arch x86_64|aarch64|riscv64`（Mac／Linux：`scripts/run-qemu.sh <arch>`）。
   2026-12-22 在 Linux 的 QEMU 8.2.2＋EDK2 實測：三架構都從 loader 開到 kernel idle（指令和腳本相近，腳本本身在 Mac／Windows 還沒試）。
