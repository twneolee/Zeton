# NovaOS — J.A.R.V.I.S

以 AI 為核心的微核心作業系統。C++ 撰寫、自製 UEFI loader、目標 x86_64 / ARM64 / RISC-V；
每個模組由 SCXML 狀態圖驅動，可熱重載；多 AI 模型監控、自我修復。

## 目錄結構

```
J.A.R.V.I.S/os/
├─ CMakeLists.txt            頂層建置（clang + lld，產生 build/<arch>/esp 或 image）
├─ include/nova/             loader / kernel / 工具共用：boot_info.h、state_section.h、statemap.h
├─ boot/
│  ├─ uefi/                  UEFI loader → BOOTX64.EFI
│  └─ scxml/                 loader 流程狀態圖（規劃改由 SCXML 驅動）
├─ kernel/
│  ├─ kernel.scxml           kernel 自己的開機狀態圖（每個 state 對映自己的 section）
│  ├─ include/nova/          kernel 介面：arch / klog / framebuffer / ipc / module / statemap_lookup
│  ├─ core/                  kmain、IPC、模組管理、開機 framebuffer、C++ 執行期
│  └─ arch/
│     ├─ x86_64/             entry.S、序列埠、linker.ld（已實作）
│     ├─ aarch64/            規劃中
│     └─ riscv64/            entry.S、MMIO UART、linker.ld（已實作，可在模擬器開機）
├─ libs/scxml/               freestanding SCXML 直譯器（kernel 用，與模擬器 JS 版逐行一致）
├─ services/                 微服務（每個都有自己的 .scxml）
│  ├─ gfx/                   顯示：GOP framebuffer → 各顯示卡驅動
│  └─ net/                   網路堆疊
├─ ai/                       AI 子系統
│  ├─ yang/                陽：AI 群組 1，監控 + 訓練
│  ├─ yin/                 陰：AI 群組 2，可與陽互換角色
│  └─ taiji/               太極：第三模型，平衡陰陽兩組、熱抽換故障 AI 模組
├─ scripts/                  build.ps1 / build.sh / run-qemu.ps1
└─ docs/                     設計文件（architecture.md）
```

## 建置與執行（Windows）

```powershell
winget install LLVM.LLVM Kitware.CMake Ninja-build.Ninja SoftwareFreedomConservancy.QEMU
cd os

# x86_64：UEFI → QEMU
.\scripts\build.ps1 -Arch x86_64      # → build\x86_64\esp
.\scripts\run-qemu.ps1

# riscv64：NovaOS 模擬器
.\scripts\build.ps1 -Arch riscv64     # → build\riscv64\image（kernel.elf、kernel.statemap、modules\、manifest.json）
cd ..\emulator; npm start             # → http://localhost:8080/ 按「載入 NovaOS」
```

x86_64 開機流程：UEFI → `EFI\BOOT\BOOTX64.EFI` → 載入 `NovaOS\kernel.elf`、`NovaOS\modules\*.scxml`、`NovaOS\kernel.statemap`
→ ExitBootServices → `kmain(BootInfo*)`。kernel 日誌從 COM1 輸出（QEMU `-serial stdio`）。

riscv64 開機流程：模擬器的 NovaOS 開機協定（`emulator/web/js/core/boot-novaos.js`）在主機端做同樣的事，
`a0 = BootInfo*`，日誌走 MMIO UART `0x10000000`。

## 每個 state 對映自己的 section

```cpp
#include <nova/state_section.h>
NOVA_STATE_TEXT(net, dhcp) void dhcp_onentry() { ... }   // → .nova.text.net.dhcp
NOVA_STATE_DATA(net, dhcp) static uint32_t xid;          // → .nova.data.net.dhcp（state 私有暫存）
NOVA_MODEL(net)            static Ipv4 address;          // → .nova.model.net（跨 state 保存）
```

建置時 `../tools/statemap`（nova-statemap）讀 `kernel.elf` 的 section 表產生 `kernel.statemap`，
loader 把它當開機檔載入，kernel 用 `statemap::find(位址)` 把例外的 PC / 存取位址對回「模組.state」。
可讀版本在 `build/kernel.statemap.txt`。

## 目前進度

- [x] UEFI loader：GOP、ACPI RSDP、ELF64 載入、SCXML 模組載入、記憶體地圖、交接
- [x] kernel：序列埠日誌、開機畫面、IPC 端點表、模組登記
- [x] state ↔ section 對映：巨集、nova-statemap 工具、kernel 位址查詢
- [ ] 實體頁框配置器 / 分頁 / higher-half
- [ ] GDT/IDT/中斷、計時器、排程器
- [x] libs/scxml 直譯器：kernel.scxml 驅動開機，6 個模組狀態圖實際執行（含跨模組 `<send>`）
- [x] SCXML trace 裝置：模組狀態圖在模擬器面板即時顯示、可設 SCXML 中斷點
- [x] 熱重載：`module::reload()` 執行中換掉模組狀態圖，載入失敗保留舊的；主機命令信箱（注入事件、熱重載）
- [x] AI supervisor（規則式第一版）：接收 `#_supervisor` 故障 → 交給值班的監控模組 → 重新載入最後一份正常版本；
      同一模組故障超過 3 次改送 `fix.unknown`（監控模組進入 training）
- [ ] AI supervisor
- [x] riscv64：在 NovaOS 模擬器開機（kernel 日誌、開機畫面、SCXML 模組、statemap）
- [ ] aarch64
- [x] 網頁模擬器（上層 `J.A.R.V.I.S/emulator/`）：RV64、SCXML 除錯器、NovaOS 開機、PC → state
