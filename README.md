# Zeton（無極）

以 AI 為核心的微核心作業系統。C++ 撰寫、自製 UEFI loader、目標 x86_64 / ARM64 / RISC-V，**只支援 64 位元**（沒有 32 位元版）；
每個模組由 SCXML 狀態圖驅動，可熱重載；多 AI 模型監控、自我修復。

## 名稱

取自「無極生太極，太極生兩儀」：

| 名稱 | 是什麼 | 程式裡 |
|---|---|---|
| 無極（Zeton） | 整個作業系統：很小的微核心，其他一切從它長出來 | 命名空間 `zeton`、`include/zeton/`、section `.zeton.*`、巨集 `ZETON_*` |
| 太極（Taiji） | AI 第三模型：平衡兩組、決定誰監控誰訓練、熱抽換故障 AI | `ai/taiji/z-taiji.scxml` |
| 陽（Yang）／陰（Yin） | AI 群組 1／群組 2：監控與訓練，可互換角色 | `ai/yang/`、`ai/yin/` |

英文名沿革：NovaOS → Wuji（2026-12-14）→ Zeton（2026-12-22，文件和程式都改了）。

## 目錄結構

```
Zeton/
├─ CMakeLists.txt            頂層建置（clang + lld，產生 build/<arch>/esp 或 image）
├─ include/zeton/             loader / kernel / 工具共用：boot_info.h、state_section.h、statemap.h
├─ boot/
│  ├─ uefi/                  UEFI loader → BOOTX64.EFI／BOOTAA64.EFI／BOOTRISCV64.EFI（說明：boot/uefi/README.md）
│  ├─ duet/                  Zeton DUET：BIOS 機器上建出 UEFI 再開 loader（boot0、boot1f32 完成；第三段進行中）
│  └─ scxml/                 loader.scxml、bootmgr.scxml：loader 與開機管理程式（\EFI\Zeton\bootmgr.efi）的流程（內嵌；ESP 上的優先）
├─ libs/sys/                 使用者程式的系統呼叫包裝、進入點、連結腳本
├─ kernel/
│  ├─ kernel.scxml           kernel 自己的開機狀態圖（每個 state 對映自己的 section）
│  ├─ include/zeton/          kernel 介面：arch / klog / framebuffer / ipc / module / statemap_lookup
│  ├─ core/                  kmain、IPC、模組管理、開機 framebuffer、C++ 執行期
│  └─ arch/
│     ├─ x86_64/             entry.S、序列埠、linker.ld（已實作）
│     ├─ aarch64/            entry.S（例外向量）、PL011、linker.ld（已實作，可在模擬器開機）
│     └─ riscv64/            entry.S、MMIO UART、linker.ld（已實作，可在模擬器開機）
├─ libs/scxml/               freestanding SCXML 直譯器（與模擬器 JS 版逐行一致）；shared/ 是使用者空間大家共用的那一份
├─ libs/service/             寫一支服務用的函式庫（說明在 include/zeton/service.h 開頭）
├─ services/                 微服務（每個都有自己的 .scxml）；services.xml 是服務清單
│  ├─ init/                  z-init：使用者空間的第一支程式，啟動、監督、重啟其他服務；有主、備兩隻
│  ├─ demo/、echo/、old/、peer/ 驗收用的測試服務，也是寫服務的範例
│  ├─ gfx/                   顯示：GOP framebuffer → 各顯示卡驅動
│  └─ net/                   網路堆疊
├─ ai/                       AI 子系統
│  ├─ yang/                陽：AI 群組 1，監控 + 訓練
│  ├─ yin/                 陰：AI 群組 2，可與陽互換角色
│  └─ taiji/               太極：第三模型，平衡陰陽兩組、熱抽換故障 AI 模組
├─ scripts/                  build、run-qemu、mkdisk-duet（BIOS 機器用的 OpenDuet 硬碟映像）、mkusb（實機測試用的 USB 映像，見 docs/實機測試.md）
├─ tools/                    主機端工具：statemap（state ↔ 位址表）、elf2efi（ELF → PE32+）、scxml-check（比對圖和程式）、mkdisk（硬碟映像）
└─ docs/                     設計文件（清單見 docs/README.md）
```

## 建置與執行（Windows）

```powershell
winget install LLVM.LLVM Kitware.CMake Ninja-build.Ninja SoftwareFreedomConservancy.QEMU

# UEFI → QEMU（三個架構都有 build\<arch>\esp：EFI\BOOT\BOOT*.EFI + Zeton\）
.\scripts\build.ps1 -Arch x86_64      # → build\x86_64\esp
.\scripts\run-qemu.ps1                # -Arch aarch64 / riscv64（Mac：scripts/run-qemu.sh <arch>）
.\scripts\mkdisk-duet.ps1             # 只有 BIOS 的機器：build\x86_64\zeton-duet.img（OpenDuet 先建出 UEFI）

# riscv64：Zeton 模擬器
.\scripts\build.ps1 -Arch riscv64     # → build\riscv64\image（kernel.elf、kernel.statemap、modules\、manifest.json）
cd ..\J.A.R.V.I.S\emulator; npm start             # → http://localhost:8080/ 按「載入 Zeton」

# aarch64：Zeton 模擬器（平台選「ARM64（virt）」）
.\scripts\build.ps1 -Arch aarch64     # → build\aarch64\image
```

UEFI 開機流程：`EFI\BOOT\BOOT{X64,AA64,RISCV64}.EFI`（Zeton UEFI loader，流程由 `boot/scxml/loader.scxml` 驅動、
圖形開機畫面）→ 載入 `Zeton\kernel.elf`、`Zeton\modules\*.scxml`、`Zeton\kernel.statemap` → ExitBootServices
→ `kmain(BootInfo*)`。詳見 `boot/uefi/README.md`。

模擬器開機：Zeton 開機協定（`emulator/web/js/core/boot-zeton.js`）在主機端做同樣的事（不經過 UEFI），
`a0`／`x0`／`rdi = BootInfo*`。

## 和 J.A.R.V.I.S 的關係

2026-12-23 從 `twneolee/JARVIS` 的 `os/` 獨立出來（歷史保留）；這裡建置時不需要 J.A.R.V.I.S。
模擬器（`emulator/`、`vm-native/`）和 SCXML Editor 留在那邊，下面這些格式兩邊都有一份，**改了要一起改**：

| 這裡（正本） | J.A.R.V.I.S |
|---|---|
| `include/zeton/boot_info.h` | `emulator/web/js/core/boot-zeton.js`、`vm-native/src/zeton_boot.h` |
| `include/zeton/statemap.h` | `emulator/web/js/core/statemap.js` |
| `include/zeton/trace.h` | `emulator/web/js/devices/scxml-trace.js` |
| `libs/scxml` | `emulator/web/js/scxml/interpreter.js`（行為要相同）、`tools/scxml-editor`（直接編譯這份） |

註解裡提到的 `emulator/…`、`vm-native/…` 都是指 J.A.R.V.I.S 裡的路徑。

## 每個 state 對映自己的 section

```cpp
#include <zeton/state_section.h>
ZETON_STATE_TEXT(net, dhcp) void dhcp_onentry() { ... }   // → .zeton.text.net.dhcp
ZETON_STATE_DATA(net, dhcp) static uint32_t xid;          // → .zeton.data.net.dhcp（state 私有暫存）
ZETON_MODEL(net)            static Ipv4 address;          // → .zeton.model.net（跨 state 保存）
```

建置時 `tools/statemap`（zeton-statemap）讀 `kernel.elf` 的 section 表產生 `kernel.statemap`，
loader 把它當開機檔載入，kernel 用 `statemap::find(位址)` 把例外的 PC / 存取位址對回「模組.state」。
可讀版本在 `build/kernel.statemap.txt`。

## 目前進度

- [x] UEFI loader：GOP、ACPI RSDP、ELF64 載入、SCXML 模組載入、記憶體地圖、交接
- [x] UEFI loader 流程改由 `loader.scxml` 驅動（ESP 上可換）、圖形開機畫面（無極／太極、流程列、日誌）
- [x] aarch64 UEFI loader（BOOTAA64.EFI）、riscv64 UEFI loader（BOOTRISCV64.EFI，經 tools/elf2efi）；
      主機端假 UEFI 測試、模擬器真 CPU 測試（kernel 開到 idle）。真的 QEMU 8.2.2＋EDK2 三架構都開到 idle（2026-12-22）
- [x] kernel：序列埠日誌、開機畫面、IPC 端點表、模組登記
- [x] state ↔ section 對映：巨集、zeton-statemap 工具、kernel 位址查詢
- [ ] 實體頁框配置器 / 分頁 / higher-half
- [ ] GDT/IDT/中斷、計時器、排程器
- [x] libs/scxml 直譯器：kernel.scxml 驅動開機，6 個模組狀態圖實際執行（含跨模組 `<send>`）
- [x] SCXML trace 裝置：模組狀態圖在模擬器面板即時顯示、可設 SCXML 中斷點
- [x] 熱重載：`module::reload()` 執行中換掉模組狀態圖，載入失敗保留舊的；主機命令信箱（注入事件、熱重載）
- [x] AI supervisor（規則式第一版）：接收 `#_supervisor` 故障 → 交給值班的監控模組 → 重新載入最後一份正常版本；
      同一模組故障超過 3 次改送 `fix.unknown`（監控模組進入 training）
- [ ] AI supervisor
- [x] riscv64：在 Zeton 模擬器開機（kernel 日誌、開機畫面、SCXML 模組、statemap）
- [x] aarch64：在 Zeton 模擬器（ARM64 virt）開機（PL011 主控台、例外向量、開機畫面、SCXML 模組、statemap）
- [x] 網頁模擬器（J.A.R.V.I.S 版本庫的 `emulator/`）：RV64、SCXML 除錯器、Zeton 開機、PC → state
