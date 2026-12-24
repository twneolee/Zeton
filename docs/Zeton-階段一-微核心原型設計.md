# Zeton 階段一：微核心原型設計

> 對應 `Zeton-設計摘要.md` §12.2 路線圖的第 1 階段：頁表與位址空間、例外與中斷、權能樹、Fastpath IPC、第一次進入使用者空間（z-init）。每一步先做 x86_64，再做 ARM64、RISC-V 64，三個都過才算完成。
>
> - 文中的 `os/…` 是 Zeton 版本庫的根目錄（2026-12-23 獨立成 `twneolee/Zeton`；在 J.A.R.V.I.S 裡是 submodule `os/`）。
> - 寫於 2026-12-22，基準 commit `6e3f3e9`（J.A.R.V.I.S）。**進度：S0–S9 完成（2026-12-23）**，第一台實機通過（2026-12-24，MacBook Air 2014）。S7、S8 實作時和原設計不同的地方見 §10.9，驗收對照見 §12.2。
> - 2026-12-23 併入 `Zeton-設計推演-2-Z-OS對話整理.md` 的需求（文中的 R1–R16）：程式自帶 SCXML、狀態頁、服務看板、主／備 z-init、熱更新的三條規則、平台順序。
> - 2026-12-23 補上：主／備 z-init 的防護（§10.5）、服務名稱加前綴 `z-`（§10.1）、PCID／ASID 的順序（§5.3）、實機測試（§12.1）。
> - 程式裡的識別字已從 `wuji` 改成 `zeton`（2026-12-22）。
> - 標 **〔定〕** 的是這份設計做的決定；標 **〔待確認〕** 的要使用者決定，集中在 §14（目前沒有）。

## 1. 目標與範圍

**做完的樣子**：三個架構開機後，kernel 建好自己的頁表、接管例外與計時器，把剩下的記憶體和硬體交給使用者空間的第一個程式 z-init。z-init 能建立執行緒和位址空間、用 IPC 互相呼叫、收硬體中斷。每支程式由自己的 SCXML 驅動；當掉時只有它自己停，z-init 知道它當在哪個 state，並把它重啟。z-init 自己也有備援。螢幕上看得到每支程式目前的狀態。

| 這一階段做 | 這一階段不做（排在哪裡） |
|---|---|
| 高位址 kernel、W^X、直接對映區 | 每個 state 一頁的頁保護（階段二之後） |
| 例外、計時器、中斷轉成通知 | 多核（階段二；資料結構先留每顆 CPU 一份） |
| 權能：Untyped、CNode、撤銷 | 多層 CNode、權能雜湊（需要時） |
| 固定優先權＋時間片 | Deadline 排程、優先權繼承（階段四） |
| 同步 IPC、Notification、故障 IPC | z-tensor-pool（階段二） |
| z-init：自帶 SCXML、重啟服務、主／備兩隻、螢幕看板 | z-debugd、z-shell（階段二） |
| 使用者程式只用整數 | FP／SIMD 狀態保存（階段二 P10，NPU／AI 之前） |
| 熱更新要守的三條規則 | 真正在執行中換核心（階段二之後） |
| | KPTI、KASLR（階段五） |

## 2. 現況：設計要面對的事實

這些都是 2026-12-22 對照程式或實測得到的。

| 事實 | 怎麼知道的 | 對設計的影響 |
|---|---|---|
| 三架構的 UEFI loader 和 kernel 在**真的 QEMU 8.2.2＋EDK2** 都開到 `init complete, idle` | 雲端實測（q35、ARM virt cortex-a72、RISC-V virt） | 設計摘要的「還沒在真 QEMU 跑過」可以結案；QEMU 可以當每一步的測試平台 |
| x86_64 交接時還在用韌體的頁表、GDT；那塊記憶體是 `EfiBootServicesData`，loader 標成 `Usable` | `main.cpp` 的 `map_type` | kernel 換成自己的 CR3、GDT、IDT、堆疊**以前，不能配置任何 Usable 頁** |
| 真韌體（QEMU＋EDK2 預設）在 ARM、RISC-V 只給 ACPI、沒有 DTB；ARM 加 `acpi=off` 則相反 | 實測 loader 日誌 | 兩種都要會讀 |
| 自家模擬器的 ARM、RISC-V 開機協定兩種都沒給 | `boot-zeton.js`、`rvboard.c` | 需要統一的硬體資訊格式（§4.2）；S0 已補上，兩版也都給 DTB |
| 網頁版 RISC-V 已換成 vm-native 的 C 核心（S-mode、Sv39／48、CLINT、PLIC、內建 SBI；2026-12-23） | `riscv-virt.js`、`boot-zeton.js` | S0 已改成 S-mode＋內建 SBI 開機 |
| vm-native 的 RISC-V 有 S-mode、Sv39／48、PLIC、內建 SBI | `rvboard.c` | S0 已改成 S-mode＋內建 SBI 開機（還沒設 `stvec` 就出例外會停下來回報） |
| vm-native RISC-V 的 `satp` 不留 ASID 位元，寫 `satp` 就清 TLB | `rv64.c` | ASID 寬度要在執行時探測，0 也要能跑 |
| 網頁版 x86_64：沒有 1 GB 頁、PCID、SMEP、SMAP（設 CR4 會 #GP），實體位址 32 位元 | `long.js`、`cpu.js` | 一律先看 CPUID；直接對映區用 2 MB 頁 |
| vm-native 的 HVF、WHPX 拿掉 TSC-deadline、x2APIC | `hvf.c`、`whpx.c` | 計時器用 Local APIC one-shot |
| 模擬器的 statemap 用 JS Number 存位址，64 位元高位址會失準（實算：間隔約 2 KB 內的位址變成同一個數） | `statemap.js` | S0 已改 BigInt（statemap、中斷點、位址顯示；`core/addr.js`） |
| trace 裝置的 Register 紀錄要的是**實體**位址，kernel 原本直接把指標送出去 | `trace.h`、`trace.cpp` | S1 已改成送換算後的實體位址 |
| 現有大小：RX 約 27–37 KB，RW 約 1.3 MB（SCXML arena 1 MB、IPC 佇列、64 KB 堆疊） | 三架構建置結果 | kernel 映像用一個 2 MB 區就夠 |

## 3. 整體做法

1. **核心不配置記憶體〔定〕**。開機時 kernel 只拿自己需要的，其餘 RAM 全部變成 Untyped 權能交給 z-init。之後每個核心物件的記憶體都由使用者空間出（seL4 的做法）。好處是沒有「核心記憶體用光」這種狀態，額度由 z-init 分配。
2. **事件式核心〔定〕**。每顆 CPU 一個核心堆疊，進核心就關中斷，做完直接回使用者空間。核心裡沒有會睡著的程式。
3. **現有的 6 個 SCXML 模組先留著〔定〕**。它們改跑在一條最低優先權的核心執行緒 `bdm`（就是現在的 idle 迴圈），可以被中斷、可以被搶。階段二再一個個搬到使用者空間；之後 `bdm`（Boot Debug Monitor）只留在開發版，z-init 載入後失效（階段二 §6.2）。
4. **三架構同一套核心**。差異只在 `kernel/arch/<架構>/`，介面見 §11。
5. **平台順序〔定〕**（R4）：每一步先在 x86_64 做通，再移植到 ARM64、RISC-V 64。三個平台都通過那一步的標準才進下一步，所以落後不會超過一步。

```mermaid
flowchart LR
  L["loader<br/>BootInfo v2"] --> E["entry.S<br/>暫時頁表"] --> M["mm::early<br/>正式頁表"] --> C["kernel.scxml<br/>驅動其餘開機"]
  C --> R["z-init<br/>使用者空間"]
  C --> K["bdm<br/>現有 SCXML 模組"]
```

### 3.1 為核心熱更新先守的三條規則〔定〕（R11）

目標是以後能在執行中換掉整顆核心：停住所有 CPU → 新核心接手原來的物件 → 執行緒從原地繼續。現在不做，但下面三條事後很難補，所以從第一行程式就守：

1. **狀態都從一個根找得到**。核心的全域狀態集中在一個 `KernelRoot` 結構（CPU 區、根 CNode、ASID 表、中斷表、排程佇列），有 magic、版本和大小。不准有散落的靜態可變資料；`bdm` 例外：階段二以後它只留在開發版，而且 z-init 載入後就失效，不用交接。
2. **物件裡不放會隨核心版本改變的指標**：不放函式指標、不放指向 kernel 映像的指標，只放直接對映區的位址（換核心後不變）。物件開頭有型別和格式版本。
3. **接手前可以反悔**。新核心先檢查 `KernelRoot` 的版本和不變量（§7.2），全部通過才動手；不通過就回到舊核心。物件格式有變時，新核心要帶著舊格式的轉換程式。

核心可以搬移（§4.1）、不配置記憶體，剛好讓新舊兩份核心能同時放在記憶體裡。`bdm` 的狀態在 kernel 映像裡、沒辦法交接，所以真正的熱更新要等階段二把模組搬出去。

做法見 `Zeton-系統熱更新設計.md`。2026-12-23 對照程式時發現還沒完全守住：`g_root` 自己（含串在衍生串列裡的 `irq_table`）、第一輪的頁表頁、日誌環都還在 kernel 映像的 `.bss`，要搬到不會被換掉的固定區（那份文件 §3、§5.1）。

## 4. 開機交接

### 4.1 高位址連結與可搬移

- 三架構的 kernel 都連結在虛擬位址 **`0xFFFF_FFFF_8020_0000`**；實體載入位址（LMA）維持現在的 `0x20_0000`、`0x4020_0000`、`0x8020_0000`。
- ELF 進入點維持**實體位址**：linker script 用 `_start_phys = _start - KVMA + KLMA; ENTRY(_start_phys)`。loader 和兩個模擬器都照 `p_paddr` 載入、跳到 `e_entry`，載入方式不用改。
  - 已試連結：三架構都成功，`.zeton.text.*`／`.zeton.data.*` 這些 orphan section 的 LMA 正確，`zeton-statemap` 產出 7 筆、0 警告。x86_64 要改用 `-mcmodel=kernel`；aarch64、riscv64 的 code model 不用改。
- **載入位址被占用時可以搬**：loader 先照 `p_paddr` 配置；失敗就配置任一塊 2 MB 對齊的記憶體，載入後進入點加上位移，並把實際位址寫進 `BootInfo.kernel_phys`。entry.S 開分頁前只用 PC 相對定址，所以不需要重定位表。只搬「執行位址和載入位址不同」的 ELF（也就是會自己開分頁的 kernel）；多要的頁會還給韌體。
- 已知限制：x86 韌體如果開了 5 層分頁（CR4.LA57），kernel 的 4 層頁表不能用，會開不起來。QEMU 的 EDK2（含 `-cpu max`）沒有開；在長模式裡關不掉，要處理得由 loader 先切換，等遇到這種機器再做。

### 4.2 BootInfo v2

開機檔上限 `kMaxBootModules` 從 16 放大到 64（階段二 P1 起是 56，因為每筆多記實體位址；服務各自是獨立 ELF，16 個不夠），新欄位接在模組表後面。到模組表為止（前 6208 bytes）的位置不變，總長 10392 bytes。

```cpp
enum class ConsoleKind : uint32_t { None = 0, Pc16550 = 1, Mmio16550 = 2, Pl011 = 3, Sbi = 4 };
enum class IrqChip : uint32_t { None = 0, Apic = 1, GicV2 = 2, GicV3 = 3, Plic = 4 };

struct PlatformInfo {            // 64 bytes
    ConsoleKind console;
    IrqChip irqchip;
    uint64_t console_base;       // 實體位址；Pc16550 是 I/O port
    uint64_t irqchip_base[3];    // Apic：LAPIC、IOAPIC；GICv2：GICD、GICC；GICv3：GICD、GICR；Plic：PLIC、0、開機那顆 hart 的 S-mode context
    uint64_t clock_hz;           // TSC、CNTFRQ_EL0、timebase-frequency
    uint32_t timer_irq;          // GIC 的 INTID；其他架構 0
    uint32_t console_irq;
    uint32_t irq_count;
    uint32_t _pad;
};
// BootInfo 尾端：
    uint64_t dtb;                // 實體位址，0 = 沒有
    uint64_t kernel_phys;        // kernel 實際載入位址
    uint32_t flags;
    uint32_t _pad;
    PlatformInfo platform;
```

- **ACPI／DTB 由 loader 解析成 `PlatformInfo`〔定〕**，kernel 不解析。模擬器知道自己的硬體，直接填。這樣解析器不在核心的信任範圍裡，三種開機方式的 kernel 程式也完全相同。
  - ACPI：MADT（APIC、GIC、PLIC）、GTDT（ARM 計時器）、RHCT（RISC-V timebase）、SPCR（主控台）。
  - x86 的 `clock_hz`：CPUID 15h；沒有就用 ACPI 的 PM 計時器（固定 3.579545 MHz）量 TSC；再沒有才用 UEFI `Stall`。`Stall` 只保證「至少」睡那麼久，實機量出來高了四成（§8.3）。
  - 已確認：QEMU 8.2.2 的 RISC-V ACPI **沒有**描述 PLIC，也沒有 UART。所以 RISC-V 的外部中斷測試用 `acpi=off`（走 DTB）；主控台退到 `Sbi`（經韌體輸出）。
  - 表格沒寫主控台時：x86 用 COM1（0x3F8），RISC-V 用 `Sbi`，ARM 沒有主控台。暫存器間隔不是 1 byte 的 16550 還不支援。
  - 解析程式是 `os/boot/uefi/platform.cpp`，ACPI 優先、DTB 補缺的；壞表格的隨機測試在 `test/host/platform_test.cpp`。
- RSDP、DTB 原封不動再交給 z-init，PCI 列舉、裝置驅動是使用者空間的事。
- 版本 2 和 1 不相容，kernel 只收 2。寫 BootInfo 的有四處，**同一個 commit 一起改**：`os/boot/uefi/main.cpp`、`emulator/web/js/core/boot-zeton.js`、`vm-native/src/zeton_boot.h`（RISC-V、ARM64 共用）、測試用的 `mock_uefi.cpp`。大小與欄位位置有 `static_assert`。

### 4.3 進入 kernel 的順序

| 順序 | 在哪裡 | 做什麼 | 失敗時 |
|---|---|---|---|
| 1 | entry.S（低位址） | 關中斷、降到 EL1（ARM）、用 PC 相對位址建**暫時頁表**（放 `.bss`）、開 MMU、跳到高位址 | 停機 |
| 2 | entry.S（高位址） | 核心堆疊、例外向量、（x86）GDT／IDT／TSS | 停機 |
| 3 | `kmain` | 檢查 BootInfo、早期主控台 | 印原因、停機 |
| 4 | `mm::init` | 掃記憶體地圖，建**正式頁表**，切換，拿掉低位址的恆等對映 | 印原因、停機 |
| 5 | `module::load_all` | 解析 SCXML | 沒有 kernel.scxml，或讀不懂，就用內建在核心裡的同一張圖（2026-12-25 定案；程式還沒改，現在是另外寫死一份順序） |
| 6 | `kernel.scxml` | §4.4 | 看狀態圖 |

第 1–4 步不由狀態圖驅動：狀態圖的原文放在 BootInfo 的模組記憶體裡，要有正式頁表才讀得到。這一段的觀察方式是早期主控台和模擬器的 StageObserver。statemap 在第 4 步之後立刻載入，之後任何一步故障都指得出 state。

暫時頁表由 `core/early.cpp` 建立。它在實體位址執行、kernel 卻連結在高位址，所以單獨用 `-fpie` 編譯，保證只有 PC 相對定址。

**暫時頁表**：恆等對映＋高位址對映 kernel 映像（2 MB 頁）、BootInfo 所在的 2 MB 區、主控台一頁。不多對映，免得 ARM 把裝置位址當成 Normal 記憶體去推測讀取。

**aarch64 要注意**：頁表是在 cache 關著的時候寫的，開 MMU 前要對那段範圍做 `dc ivac`。模擬器和 QEMU TCG 都沒有真的 cache，**漏了也測不出來**，只能靠程式審查和之後的實機。

### 4.4 新的 kernel.scxml

動作從「一律送 done」改成可以回報事件（和 loader 的 `kActions` 一樣），所以失敗的去向由狀態圖決定。

```xml
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" name="kernel" initial="console">
  <state id="console"> <!-- 主控台：序列埠可以印字 -->
    <transition event="done" target="memory"/>
  </state>
  <state id="memory"> <!-- 檢查記憶體：可寫的都不能執行 -->
    <transition event="done" target="traps"/>
    <transition event="error.*" target="panic"/> <!-- error.wx：有記憶體可寫又可執行 -->
  </state>
  <state id="traps"> <!-- 中斷與計時器：等到第一次計時器中斷才算過 -->
    <transition event="done" target="framebuffer"/>
    <transition event="error.*" target="panic"/> <!-- error.irq：中斷控制器不能用；error.timer：1 秒內沒有計時器中斷 -->
  </state>
  <state id="framebuffer"> <!-- 畫面：沒有螢幕也繼續 -->
    <transition event="done" target="ipc"/>
  </state>
  <state id="ipc"> <!-- 權能：剩下的記憶體變成權能 -->
    <transition event="done" target="modules"/>
    <transition event="error.*" target="panic"/> <!-- error.memory：記憶體不夠 -->
  </state>
  <state id="modules"> <!-- 模組：啟動還在核心裡的 5 個 -->
    <transition event="done" target="statemap"/>
  </state>
  <state id="statemap"> <!-- state 對照表：試查幾個已知位址，當掉時才查得出 state -->
    <transition event="done" target="root"/>
  </state>
  <state id="root"> <!-- 叫起 z-init：交出記憶體和硬體 -->
    <transition event="done" target="idle"/> <!-- z-init 開始跑了 -->
    <transition event="error.*" target="degraded"/> <!-- error.root：z-init 起不來；error.root.missing：沒有 z-init.elf -->
  </state>
  <state id="idle"> <!-- 開機完成：沒有動作，之後有事才動 -->
    <transition event="root.lost" target="degraded"/> <!-- 兩隻 z-init 都死了 -->
  </state>
  <state id="degraded"/> <!-- 降級：核心、模組、主機命令還活著，方便查問題 -->
  <final id="panic"/> <!-- 停機：印出原因和停在哪個 state -->
</scxml>
```

| state | 動作 |
|---|---|
| `memory` | 回報記憶體用量、走一遍頁表檢查 W^X，違反就送 `error.wx` |
| `traps` | 中斷控制器、計時器；等到第一次計時器中斷才送 `done`，1 秒沒來送 `error.timer`；中斷控制器不能用送 `error.irq`（S2 完成）。之後 `bdm` 一直開著中斷執行 |
| `ipc` | 物件表、現有的模組佇列 |
| `root` | 載入 z-init.elf、建立它的權能，排入排程。沒有 z-init.elf 送 `error.root.missing` |
| `idle` | `bdm` 執行緒的常態 |
| `degraded` | z-init 起不來，或主、備兩隻都死了（`root.lost`）：模組、除錯信箱還活著，方便查問題（出貨版改成重開機） |

`emulator/tests/zeton.test.mjs` 檢查 state 順序，要跟著改。

## 5. 位址空間

### 5.1 虛擬位址配置

| 範圍 | 用途 | 屬性 |
|---|---|---|
| `0x0` – `0xFFFF` | 永遠不對映（抓空指標） | — |
| `0x1_0000` – `0x3F_FFFF_FFFF` | 使用者空間，上限 `kUserTop = 0x40_0000_0000`（256 GB） | 依 Frame 權能 |
| x86_64、aarch64：`0xFFFF_8000_0000_0000` 起<br/>riscv64（Sv39）：`0xFFFF_FFC0_0000_0000` 起，最多 128 GB | **直接對映區**：全部 RAM | RW、不可執行；和 kernel 的唯讀段重疊的頁改成唯讀 |
| `0xFFFF_FFF0_0000_0000` 起 4 GB | 裝置（MMIO）視窗 | Device／UC、RW、不可執行 |
| `0xFFFF_FFF8_0000_0000` 起 | 核心堆疊，保留給多核。現在兩個堆疊（`bdm` 64 KB、例外與系統呼叫 16 KB）都在 kernel 映像的 `.bss`，`bdm` 那個下面留一頁不對映 | RW、不可執行 |
| `0xFFFF_FFFF_8000_0000` 起 2 GB | kernel 映像 | .text RX、.rodata R、其餘 RW |

- 只有直接對映區的起點因架構而異，其他三架構相同。用 Sv39 的大小當共同上限，QEMU 和 vm-native 都支援；Sv48 之後再開。
- `kUserTop` 遠低於 x86 的非正規位址，`SYSRET` 不會遇到非正規 RIP。設定執行緒 PC 時仍然要檢查 `< kUserTop`。
- **不留可寫又可執行的別名**：直接對映區裡，kernel .text／.rodata 那一段要拆成 4 KB 頁設唯讀。

### 5.2 頁表

- 4 KB 頁，葉節點支援 4 KB 和 2 MB。1 GB 頁不用（網頁版 x86 沒有）。
- 核心半部的頂層項目開機時全部建好，之後不再增減，所以建立新位址空間時抄一份就好（x86、RISC-V）。ARM 用 TTBR1，不用抄。
- 核心頁標 Global（x86 PGE、ARM nG=0、RISC-V G）。

| | x86_64 | aarch64 | riscv64 |
|---|---|---|---|
| 核心不能執行使用者頁 | SMEP（有才開） | PXN | 硬體固定如此 |
| 核心不能讀寫使用者頁 | SMAP（有才開） | PAN（有才開） | SUM = 0 |
| 記憶體種類 | PAT：WB、UC、WC | MAIR：Normal WB、Device-nGnRE、Normal NC | 依平台 PMA |
| A／D 位元 | 硬體 | 軟體：建立時就設好 AF | 建立時就設好 A、D |
| 位址空間編號 | PCID；沒有的 CPU 切換時清非 Global 的項目 | ASID；只有 8 位元的 CPU 切換時清掉 | ASID；不到 10 位元的 CPU 切換時清非 Global 的項目 |

- **階段一的核心從不直接讀寫使用者記憶體〔定〕**：系統呼叫的參數全部走暫存器。這樣沒有「檢查完又被改掉」的問題，SMAP／PAN 可以一直開著。

### 5.3 ASID 與 TLB

- S4 的做法：每個 AddressSpace 有一個編號（1–1023）加 22 位元的世代，Frame、PageTable 的權能記著自己對映在哪個編號。位址空間銷毀後編號重發，世代不同就知道舊的紀錄不能信；拿掉對映前還會核對頁表裡真的是同一頁。
- PageTable 不能複製，只能裝在一個地方；`Unmap` 時內容清成 0，才能裝到別處。

- 硬體的編號（x86 的 PCID、ARM 和 RISC-V 的 ASID）就用這個編號。重發編號時清掉上一位主人留下的項目。
- 探測到寬度不夠（或 x86 沒有 PCID）時，切換位址空間就清非 Global 的項目。開機日誌有一行 `[mm] address space ids: 12 bits`，沒有用時是 `none, TLB flushed on every switch`。
- **先補 PCID／ASID，再考慮組語〔定〕**：S9 補上（2026-12-23）。省下的是切換後重新查頁表的時間，不會出現在指令數裡（§8.3），要在實機上量時間才看得到。
- **x86 清「沒在用的」位址空間要延後**：`INVLPG` 只清得到目前的編號，`INVPCID` 又不是每顆 CPU 都有。所以先記下「這個編號有東西要清」，下次換到它時不留項目（CR3 的 bit 63 = 0）。做法在 `kernel/arch/x86_64/include/zeton/arch_pcid.h`。
- 有些 x86 CPU（Alder Lake 等）開了 PCID 後 `INVLPG` 清不掉 Global 的項目。核心只對使用者的頁用它，那些都不是 Global；以後要改核心的對映時要注意。
- unmap 以後要清 TLB 才能回報成功。多核時這裡要廣播，現在先把介面定成 `tlb_invalidate(asid, va)`。

### 5.4 開機期的頁框

`mm::init` 有一個只進不退的配置器：從 `BootInfo.memory` 挑最大的一塊 Usable（最多 1 GB），用途只有正式頁表和核心堆疊。規則：

1. 正式頁表以外的東西，都等切換到正式頁表**以後**才配置。
2. 正式頁表分兩輪建：第一輪只對映 kernel 映像、主控台和挑出來的那塊 RAM，頁表頁從 `.bss` 的固定區拿（24 頁）；切換後第二輪對映其餘 RAM，頁表頁從那塊 RAM 拿，所以和機器有多少 RAM 無關。
3. 低 1 MB（x86）永遠不用。
4. `KernelImage`、`BootModules` 保留；`BootloaderReclaim`、`Usable` 在切換後可用。直接對映區只對映這四種和 `AcpiReclaim`；`Reserved`、`Mmio` 不對映，免得 ARM 對裝置做推測讀取。
5. 記憶體地圖超過 256 筆時 loader 目前直接截斷、沒有訊息。改成印警告並設 `flags`，少用記憶體沒關係，但要看得到。

剩下的 RAM 切成 2 的次方大小、對齊的區塊，變成 Untyped 交給 z-init。

## 6. 例外、中斷、計時器

### 6.1 進入核心

| | x86_64 | aarch64 | riscv64 |
|---|---|---|---|
| 系統呼叫 | `SYSCALL` | `SVC #0` | `ecall` |
| 每顆 CPU 的指標 | `swapgs` → GS（多核時；現在只有一顆，用固定位址） | TPIDR_EL1（多核時） | sscratch（使用者模式時）→ tp |
| 核心堆疊 | per-CPU 區／TSS.RSP0 | SP_EL1 | per-CPU 區 |
| 特別處理 | #DF、NMI、#MC 用 IST；NMI 看 GS MSR 判斷要不要 `swapgs` | — | — |

- 從使用者空間進來：暫存器存進目前執行緒的 TCB。
- 從核心進來只有兩種合法情況：中斷了 `bdm`（存進 `bdm` 的 TCB），或核心自己出錯（panic）。

### 6.2 故障怎麼處理

| 來源 | 處理 |
|---|---|
| 使用者執行緒，有設故障端點 | 執行緒停在 `Faulted`，核心替它送一則故障 IPC（§8.5） |
| 使用者執行緒，沒有故障端點 | 執行緒停住，核心日誌印原因 |
| `bdm` 執行 SCXML 模組的動作時 | 用 `statemap` 查出模組與 state → `module::report_fault` → 現有的 AI supervisor 流程；只丟棄那次動作，直譯器把這一步走完（不再執行動作）、狀態圖凍結，等 supervisor 重新載入（S2 完成） |
| 核心本身 | panic：印暫存器、`模組.state`、最近的日誌，停機 |

第三列讓現在的自我修復流程第一次能接住**真的**例外，不只是狀態圖自己送的 `supervisor.fault`。動作執行到一半被丟棄時，它改到一半的模組資料靠重新載入狀態圖復原；它若改了共用的核心資料就救不回來，所以動作只准碰自己的 `.zeton.data`／`.zeton.model`。

S2 的規則：

- 只救模組的動作。`kernel` 自己的動作、NMI／#DF／SError，以及**關著中斷時**的故障一律停機：關中斷表示核心正在改共用資料，丟掉會留下改到一半的東西。
- 同一模組故障超過 3 次就放棄，狀態圖停在故障的 state（日誌標 `FROZEN`），其他模組照常。
- 例外和中斷有自己的堆疊（x86 用 IST，ARM 用 SP_EL1、`bdm` 用 SP_EL0，RISC-V 用 `sscratch` 換），所以動作把核心堆疊用爆也救得回來。
- 動作卡在迴圈裡不回來目前救不了：它在 `bdm` 裡，會卡住其他模組和主機命令，但使用者程式照常（優先權比較高）。

### 6.3 計時器與中斷

| | x86_64 | aarch64 | riscv64 |
|---|---|---|---|
| 時鐘 | TSC | CNTVCT_EL0 | `time` |
| 鬧鐘 | Local APIC one-shot（用 TSC 校正） | CNTV_CVAL_EL0 | SBI TIME |
| 外部中斷 | I/O APIC → LAPIC | GICv2／v3 | PLIC（S-mode context） |
| 關掉 | 8259 全遮罩 | — | — |

- **不用固定的 tick〔定〕**：鬧鐘設在「目前時間片結束」和「最近的執行緒計時器」裡較早的那個。idle 時沒事就真的睡（`hlt`／`wfi`），現在的忙碌輪詢改掉。
- 主機命令信箱（trace 裝置）沒有中斷，`bdm` 在有這個裝置時每 10 ms 醒來看一次；沒有這個裝置就一直睡到有中斷。
- 主控台收到字會發中斷。S6 起 z-init 拿走這條線：中斷 → 訊號 → z-init 讀字並印出來，`bdm` 再印出每個模組目前的 state。沒有 z-init 時由 `bdm` 直接處理。
- PLIC 的 context 每顆 hart 不同，開機的也不一定是 hart 0：loader 用 `RISCV_EFI_BOOT_PROTOCOL` 問開機的是哪顆，再從 DTB 的 `interrupts-extended`（或 ACPI 的 RINTC）找出 context，放在 `irqchip_base[2]`。
- 沒有描述 PLIC 的機器（QEMU 8.x 的 ACPI）只有計時器中斷，照樣能開。
- 裝置中斷：核心**遮住那條線、送 EOI、對綁定的 Notification 發訊號**。驅動處理完呼叫 `IrqHandler.Ack` 才解除遮罩。驅動當掉時，中斷線維持遮住，不會拖垮系統。
- S6 的規則：
  - 一條線同時只有一份 `IrqHandler`（可以複製）。最後一份消失時線收回來，主控台那條還給 `bdm`。`Bind` 以前不能 `Ack`。
  - 驅動照「讀乾淨 → `Ack` → 再讀一次」的順序：上緣觸發的線（x86 的 0–15）遮著時來的中斷會不見。
  - RISC-V 的 PLIC 用「優先權 0」遮線，不能關掉來源的開關：沒有開的來源，PLIC 會忽略「完成」，那條線之後就再也不會有中斷。

## 7. 權能與核心物件

### 7.1 物件

| 物件 | 大小 | 用途 |
|---|---|---|
| Untyped | 2^n，n ≥ 6 | 還沒決定用途的記憶體。裝置位址是「裝置 Untyped」，只能變成 Frame，內容不清零 |
| CNode | 64 B × 2^n 格 | 權能表 |
| Thread | 1 KB | 執行緒（TCB）：暫存器、優先權、CNode、AddressSpace、故障端點、計時器 |
| AddressSpace | 4 KB | 頂層頁表；ASID 記在核心的固定表（1024 個） |
| PageTable | 4 KB | 中間層頁表，由使用者空間提供 |
| Frame | 4 KB、2 MB | 可以對映的記憶體 |
| Endpoint | 64 B | 同步 IPC 的會合點 |
| Notification | 64 B | 64 個訊號位元 |
| Reply | 權能，不占物件 | 回覆某個呼叫者，用一次就消失 |
| IrqControl → IrqHandler | 核心固定表 | 前者能產生後者；後者代表一條中斷線 |
| IoPort（x86） | 只在權能裡 | 一段 I/O port；讀寫由核心代做 |

### 7.2 權能格

```cpp
struct CapSlot {            // 64 bytes，一條 cache line
    uint64_t object;        // 物件的核心位址；Untyped／Frame 是實體位址
    uint8_t  type, rights;  // rights：R W X G（G = 可以隨 IPC 轉送）
    uint8_t  size_bits, flags;
    uint32_t badge;         // Endpoint／Notification：收到的人用它認出是誰
    uint64_t extra;         // Untyped：用到哪裡；Frame：對映在哪個位址
    uint32_t aspace, depth; // Frame：對映在哪個位址空間；depth：衍生深度
    CapSlot *prev, *next;   // 衍生串列
    CapSlot* dying_next;    // CNode 銷毀時借用第 0 格的這兩個欄位
    uint64_t dying_pos;
};
```

- **一個執行緒一張平的 CNode〔定〕**，權能編號就是索引。多層樹等真的需要再做。
- **衍生關係用一條串列加深度表示**：某個權能的後代，就是串列上接在它後面、深度比它大的那些。複製、鑄造（加 badge、減權利）、Retype 出來的都是後代。
- `Delete` 只刪那一格，它的後代改掛到上一層（別人手上的複本不受影響）。
- Untyped 不能複製，只能移動或再切小：兩份 Untyped 會切出重疊的物件。
- CNode 的最後一個權能沒了，裡面的權能要全部清掉，裡面又可能裝著別的 CNode、甚至自己。做法是不遞迴：排進「銷毀中」的佇列慢慢清；沒清完以前，任何會改權能的操作都先幫忙清、並回 `Again`，所以那塊記憶體不會提早被重用。
- `Revoke` 撤到連自己那一格都沒了（權能放在從它切出來的 CNode 裡）時回 `Aborted`。
- `Revoke` 刪掉所有後代。Untyped 的後代全部清掉後，用量歸零，整塊可以重用。
- 刪到物件的最後一個權能時銷毀物件：執行緒停掉、端點上排隊的人拿到 `Aborted`、Frame 解除對映並清 TLB。

**不變量**（host 測試每一步都檢查）：

1. 同一塊 Untyped 切出來的物件互不重疊，都在範圍內。
2. 後代的權利不會比祖先多。
3. 型別不是裝置的 Frame 在交出去之前一定清過零。
4. 核心正在用的記憶體（頁表、TCB、CNode）不會同時是可對映的 Frame。
5. 沒有權能指著的物件，記憶體裡不會還有指標指著它（包含排程佇列、端點佇列、計時器）。

### 7.3 方法

對核心物件的權能做 `Call`，tag 的 label 是方法編號。

| 物件 | 方法 |
|---|---|
| Untyped | `Retype(型別, 大小, 目的 CNode, 起始格, 個數)` |
| CNode | `Copy`、`Mint`、`Move`、`Delete`、`Revoke` |
| Thread | `Configure(CNode, AddressSpace, 故障端點)`、`SetRegs`、`GetRegs`、`SetPriority`、`Resume`、`Suspend`、`BindNotification`、`SetTimer(到期時間, 位元)`、`SetRecvSlot` |
| AddressSpace | `MapTable(PageTable, va)`、`Map(Frame, va, 權限, 快取種類)`、`Unmap(Frame 或 PageTable)`。缺中間層頁表時 `Map` 回 `NoTable` 和缺第幾層 |
| IrqControl／IrqHandler | `Get(irq, 目的格)`／`Bind(Notification, 位元)`、`Ack` |
| IoPort | `In(port, 寬度)`、`Out(port, 寬度, 值)` |

- 執行緒不能設定比自己高的優先權。
- `Map` 拒絕同時可寫又可執行。
- **核心裡最長的不可中斷時間**：`Revoke` 每刪 64 個就回 `Again`，由函式庫重複呼叫；`Retype` 一次最多清零 2 MB，更多要分次。另一個和數量有關的是 `Delete` 一個有很多後代的權能（後代要逐一改深度）。階段四要求即時性時再切小。

### 7.4 z-init 一開始拿到的

| 格 | 權能 |
|---|---|
| 0 | 空（永遠無效） |
| 1、2、3 | 自己的 CNode（8192 格，512 KB；階段二 P1 加大）、Thread、AddressSpace |
| 4 | IrqControl |
| 5 | IoPort 0–0xFFFF（只有 x86_64） |
| 6 | InitInfo 頁（唯讀） |
| 7 | 空的 |
| 8 | z-init 自己的物件所在的那塊 Untyped |
| 9 | 空的。framebuffer 的位址在 InitInfo 裡，從涵蓋它的裝置 Untyped 切 |
| 16 起 | 一般 Untyped、裝置 Untyped，接著是開機檔的 Frame（唯讀，每頁一格）：`z-init.elf`、`services.xml`、`services/` 底下的。名稱、大小、從哪一格開始寫在 InitInfo 最後一頁的 `FileInfo` 表 |
| 800 起 | z-init 自己分配，每一格的用途固定（`services/init/init.h`） |
| 4096 起 | 核心日誌環、序列埠、trace 裝置（階段二 P1，轉給 z-debugd） |

- 第 8 格讓備援 z-init 在接手後，可以用 `Revoke` 把舊的那隻整個回收，不留垃圾。CNode 不在這塊裡面，所以回收時不會連共用的 CNode 一起消失。
- 畫面在 `root` 完成後交給 z-init，核心不再畫；只有 panic 時核心會直接蓋過去。
- InitInfo 對映在 z-init 的位址空間，內容是格子範圍、每塊 Untyped 的位址大小、framebuffer、RSDP、DTB、`clock_hz`。
- 裝置 Untyped 涵蓋**所有不是 RAM 的實體位址**，因為 PCI 的 BAR 不會出現在 UEFI 記憶體地圖上。扣掉核心自己用的中斷控制器；開發版再扣掉主控台 UART。

## 8. IPC

### 8.1 暫存器

設計摘要已定「1 個 tag＋7 個字」。這裡補上目標權能要放哪裡，並定案 x86_64 的對應〔定〕。`D` 是操作與權能編號。

| | D | tag | MR1–MR7 | 會被破壞 |
|---|---|---|---|---|
| aarch64 | x8 | x0 | x1–x7 | — |
| riscv64 | t0 | a0 | a1–a7 | — |
| x86_64 | rax | rdi | rsi、rdx、r10、r8、r9、r12、r13 | rcx、r11（`SYSCALL` 自己用掉） |

```
D 進入：[7:0] 操作   [31:8] 0   [63:32] 權能編號
D 回來：[7:0] 狀態   [31:8] 0   [63:32] 送來的人的 badge
tag   ：[2:0] 用到幾個 MR   [3] 帶一個權能   [31:4] 0   [63:32] label
```

- 核心固定抄滿 7 個 MR，不看長度（省分支）。沒用到的 MR 由使用者端的函式庫清零，避免漏出自己的暫存器內容。
- label `0xFFFF_FFF0` 以上保留給核心（訊號、故障）。使用者送出這個範圍的 label 一律回 `BadArg`，不然任何人都能對故障端點假造故障訊息。
- 帶權能時，MR7 放送出者的格號，權能要有 G 權利；接收者事先用 `SetRecvSlot` 指定放哪一格，收到時 MR7 是那一格的號碼，沒放成是 0。一次最多一個。

### 8.2 操作

| 編號 | 操作 | 對 Endpoint | 對 Notification | 對其他物件 |
|---|---|---|---|---|
| 0 | `Call` | 送出並等回覆 | — | 呼叫方法 |
| 1 | `ReplyRecv` | 回覆上一個呼叫者，再等下一則 | — | — |
| 2 | `Send` | 送出，等對方收 | 設定訊號位元，不等 | — |
| 3 | `Recv` | 等訊息 | 等訊號，取走並清零 | — |
| 4 | `TrySend` | 沒人在等就回 `WouldBlock` | — | — |
| 5 | `TryRecv` | 沒訊息就回 `WouldBlock` | 沒訊號就回 `WouldBlock` | — |
| 6 | `Reply` | 只回覆，不等 | — | 對 Reply 權能：回覆那個人 |
| 7 | `SaveReply` | 把目前的呼叫者存成 Reply 權能，之後再回 | — | — |
| 8 | `Yield` | （不看權能） | | |
| 13 | `DebugGetc` | （不看權能；只有開發版）主控台收到的字放在 MR1，沒有是 ~0 | | |
| 14 | `DebugIpc` | （不看權能；只有開發版）MR1 = 1 關掉快速路徑，量測和對答案用 | | |
| 15 | `DebugPutc` | （不看權能；只有開發版） | | |

狀態碼：`Ok`、`BadCap`、`BadRights`、`BadOp`、`BadArg`、`NoMemory`、`SlotBusy`、`WouldBlock`、`Aborted`、`Again`、`NoTable`。

### 8.3 Fastpath

`Call` 和 `ReplyRecv` 在下面條件都成立時走快速路徑，否則走一般路徑，**結果必須相同**：

1. 權能是 Endpoint 且權利足夠，或是有效的呼叫者。
2. 對方已經在等（`Call`：有人在 `Recv`；`ReplyRecv`：端點上沒有人在排隊送，也沒有待處理的訊號）。
3. 沒有帶權能。
4. 對方的優先權不低於任何可以跑的執行緒。

快速路徑直接切到對方：換位址空間、訊息從一個 TCB 抄到另一個、不進排程器。

先用 C++ 寫，三架構共用，量過再決定要不要寫組語。目標：單程 200 條指令以內，用模擬器的指令計數量，每次 commit 都記錄。真正的週期數要等 HVF／實機。

量到的（S5，2026-12-23，clang -O2；單程，含進出核心和兩邊使用者程式自己的約 14 條）：

| | x86_64 | aarch64 | riscv64 |
|---|---|---|---|
| 快速路徑，同一個位址空間 | 166 | 172 | 198 |
| 快速路徑，跨位址空間 | 207 | 220 | 237 |
| 一般路徑，同一個位址空間 | 527 | 483 | 568 |

S9 再量（2026-12-23）：同一個位址空間 167／173／199，跨位址空間 210／221／241，一般路徑 542／502／573。x86_64 真的用到 PCID 時，跨位址空間是 221（多 11 條，換到不必清 TLB；Bochs 量的）。

實機時間（2026-12-24，MacBook Air 2014，Core i5 1.4 GHz，有 PCID；z-init 量的一萬次來回，除以 2 是單程）。TSC 格數是量到的；括號裡的時間是照這顆 CPU 標示的 1.4 GHz 換算的：

| | 同一個位址空間 | 跨位址空間 |
|---|---|---|
| 快速路徑 | 730 格（約 520 ns） | 1054 格（約 750 ns） |
| 一般路徑 | 933 格（約 670 ns） | 1271 格（約 910 ns） |

- **更正**：當天日誌上印的是 363／524／464／632 ns，偏低約三成。原因是 loader 用韌體的 `Stall` 量 TSC，而這台的 `Stall` 多睡了四成，把 1.4 GHz 量成 2.01 GHz。loader 已經改用 ACPI PM 計時器量，還沒在這台上重跑確認。

- 快速路徑的指令只有一般路徑的三分之一，時間卻只少兩成：時間多半花在進出核心這類固定成本。所以**改寫組語省下幾十條指令，效果可能不大**，要先量清楚時間花在哪裡。
- 只量了一次，而且這台可能抓不到電池，Mac 在這種情況下會降低 CPU 速度，數字可能偏慢。沒有 PCID 時的時間還沒量，所以還不知道 PCID 省了多少。
- 同一個位址空間達到目標；**跨位址空間多約 40–50 條，還沒到 200**。最大宗是存取全部暫存器（RISC-V 約 80 條），C++ 的部分約 90 條。要再少得寫組語；PCID／ASID 已經補上（§5.3），等有真實用途和實機的時間再決定。
- 進核心時暫存器直接存進目前執行緒的 TCB，回去時從 `current` 的 TCB 還原，所以換執行緒不用抄。
- 同級直接接手時，對方用剩下的時間片。不然互相呼叫的兩條執行緒每次都拿到新的 10 ms，同級的第三條永遠輪不到。
- 還欠著回覆就又 `Recv`：原來的呼叫者拿到 `Aborted`。Reply 權能沒用就丟掉也一樣。

### 8.4 Notification 與等待兩種來源

- 訊號的 badge 會被 OR 進 64 位元的字，所以 badge 用一個位元代表一個來源；`Recv` 一次取走全部。
- 沒有 badge 的 Notification 權能，由送的人用 MR1 指定位元（64 個都能用）；發給別人的都要加 badge。`Bind`、`Send` 都照這個規則。
- 在 Notification 上 `Recv` 不會放棄欠著的回覆，所以處理請求到一半可以等中斷。
- 執行緒計時器：`SetTimer` 給時鐘的原始值，到期時對綁定的 Notification 發訊號，一次。核心用一條照時間排好的串列，插入要走過比它早到期的那些。
- 訊號比端點上排隊的請求先收。
- 一個 Notification 可以綁到一條執行緒。綁定後，這條執行緒在 Endpoint 上 `Recv` 時，有訊號也會醒來（tag 的 label = 0xFFFFFFFF，MR1 = 訊號位元）。驅動就能只用一條執行緒同時等請求和中斷。

### 8.5 故障訊息

核心以故障執行緒的名義對它的故障端點做一次 `Call`，label 0xFFFFFFFE：

| MR1 | MR2 | MR3 | MR4 | MR5 |
|---|---|---|---|---|
| 種類：1 頁故障、2 非法指令、3 斷點／單步、4 除法或對齊、5 用了 FP、6 其他 | PC | 存取位址 | 1 讀、2 寫、3 執行 | 架構原始代碼（ESR、scause、錯誤碼） |

處理者可以補上對映後 `Reply`，執行緒從原指令重來；也可以用 `SaveReply` 先留著慢慢查。回覆的 label 決定怎麼繼續，故障的人其他暫存器都不變：

| label | 結果 |
|---|---|
| 0 | 從原指令重來 |
| 1 | 從 MR1 的位址繼續（跳過斷點用） |
| 其他 | 不救，停在 `Faulted` |

處理者消失、端點或 Reply 權能沒了，也是停在 `Faulted`，不會自己又跑起來。要重新使用一條等著處理的執行緒，先 `Suspend` 再 `SetRegs`。故障端點的權能要有 W。
z-debugd（階段二）就建立在這上面。每條執行緒設定故障端點時，用的是帶不同 badge 的權能，收到的人就知道是誰故障；badge 是建立者鑄造的，故障的程式改不了。

### 8.6 SCXML 的 `<send>` 怎麼對應〔定〕

`<send>` 的語意是「丟進對方的外部佇列就走」，不能直接用同步 IPC：兩個服務互送會互等而卡死。所以：

- **事件**（`<send>`）：兩個服務之間一塊共享記憶體的環形佇列＋對方的 Notification。
- **要回答的請求**：同步 `Call`。原則是只能由上層呼叫下層（z-init → 服務 → 驅動），不能反向 `Call`。

階段一模組還在核心裡，`<send>` 維持現有的佇列。目前的 `ipc::Message`、`create_endpoint` 沒有真正的使用者，改名搬進模組管理，把 `ipc` 這個名字讓給新的 IPC。

### 8.7 SCXML 的 `<invoke>` 怎麼對應〔定〕

用起來像 Windows 的 DLL：進入 state 才載入，離開就卸下。但**不把別人的程式碼載進自己的位址空間**：真的那樣做，被載入的一方當掉會連呼叫的一方一起帶走，權能也分不開。所以分兩種：

| `type` | 載入什麼 | 在哪裡跑 | 用途 |
|---|---|---|---|
| `scxml`（沒寫就是這種） | 一張子圖，動作的程式建置時就連結好 | 同一支程式裡 | 把大圖拆小；一張圖最多 64 個 state |
| `zeton:service` | 一支服務（另一個 ELF） | 自己的位址空間、自己的權能 | 用到才啟動的驅動、除錯介面 |

- **時機照 W3C**：這一輪轉移全部做完、state 還在，才啟動；離開 state 就取消。
- **`zeton:service` 由 z-init 做**，呼叫的程式只能提出請求，而且只能要清單裡允許它要的（階段二 §4.1）。取消時照重啟的回收流程，驅動要先停裝置（階段二 §8.5）。
- 事件：子對父用 `<send target="#_parent">`，父對子用 `#_<id>`；子圖走到頂層 `<final>`，父收到 `done.invoke.<id>`。起不來、不准、或已經被別人叫起來，父收到 `error.invoke.<id>`。
- 被叫起來的服務當掉，z-init 照常重啟，父不用管；到了「放棄」才送 `error.invoke.<id>`。
- **父死了，子一起收掉**，不留沒人管的服務。父重啟後從頭走狀態圖，自然會再要一次。
- 直譯器沒有運算式，所以 `src`、`id` 只收固定文字，`<param>`、`srcexpr`、`autoforward` 載入時拒絕。
- 核心跑的 `kernel.scxml` 不提供 `<invoke>`，照舊拒絕載入。

## 9. 執行緒與排程

```mermaid
stateDiagram-v2
  [*] --> Inactive
  Inactive --> Ready: Resume
  Ready --> Running: 排程器選中
  Running --> Ready: 時間片用完／被搶／Yield
  Running --> SendWait: Call／Send 沒人在等
  Running --> RecvWait: Recv 沒訊息
  Running --> ReplyWait: Call 對方收下了
  SendWait --> Ready: Send 被收下
  SendWait --> ReplyWait: Call 被收下
  RecvWait --> Ready: 收到訊息／訊號
  ReplyWait --> Ready: 收到回覆
  Running --> Faulted: 例外
  Faulted --> Ready: 處理者回覆
  Running --> Inactive: Suspend
```

- 圖上省略：在任何等待狀態都可以被 `Suspend` 回到 `Inactive`；等待的端點、或該回覆它的執行緒被銷毀時回到 `Ready`，狀態碼 `Aborted`。
- 64 級優先權，每級一條佇列，用 64 位元的點陣圖找最高級。同級輪流，時間片 10 ms。
- 優先權 0 只有 `bdm`。使用者程式若一直忙碌，現有的 SCXML 模組會餓到；這是過渡期的取捨，z-init 平常要睡著等事件。
- `bdm` 是核心裡唯一會被中斷的程式，所以它碰到核心共用的資料（日誌、排程佇列）時要先關中斷。
- 上圖寫成 `kernel/thread.scxml` 當作規格，核心用 enum 實作。主機端測試替每條執行緒跑一份圖，核心每改一次狀態就對一次答案；圖上 21 條轉移都要真的走過（2026-12-23）。以那份圖為準，比上面的示意圖完整。
- 每條執行緒的狀態轉移還沒有送進 trace 裝置（模擬器的 SCXML 面板看不到執行緒），等階段二的 z-debugd 一起做。
- 使用者碰 FP／SIMD 指令時產生種類 5 的故障：x86 設 CR0.TS、ARM 設 CPACR、RISC-V 設 FS = 0（RISC-V 的硬體不分，會是種類 2 非法指令）。
- TCB 預留「外來」旗標：設了之後所有系統呼叫都轉成故障 IPC。階段四的 Linux 相容層靠它攔截 `svc #0`／`syscall`，現在只留位置。

## 10. z-init 與服務

### 10.1 載入

- `os/services/init/`，靜態連結的 ELF64，放在 ESP 的 `\Zeton\z-init.elf`；模擬器映像的 `manifest.json` 把它列在 `modules` 裡，載入程式不用改。loader 和 `kernel.statemap` 一樣把它當開機檔載入。
- 其他服務是各自獨立的 ELF（R8），放 `\Zeton\services\*.elf`，同樣當開機檔載入，由 z-init 載入執行。
- **服務名稱加前綴 `z-`〔定〕**：檔名、SCXML 名稱、看板和日誌都用同一個名稱，例如 `z-npud.elf`、`z-npud.scxml`。**前綴只到服務這一層**：服務裡面的 C++ 識別字、section、函式、目錄、state 和事件名稱都不加，程式裡照樣寫 `npud`，框架比對時去掉圖名開頭的 `z-`。名稱中間的 `-` 在程式裡寫成 `_`（`z-tensor-pool` → `tensor_pool`）。第一支程式同樣叫 `z-init`（檔案 `z-init.elf`）。程式已在 2026-12-23 改好，範圍見 `Zeton-交接-程式改名-z前綴.md`。
- kernel 裡有一個小的 ELF 載入器，**只用來啟動 z-init**，只收：靜態、頁對齊、沒有同時可寫又可執行的段、全部在 `kUserTop` 以下。
- 使用者端函式庫 `os/libs/sys/`：系統呼叫包裝、權能格管理、對映輔助、ELF 載入、heap。三架構各一個小標頭檔。

### 10.2 每支程式自帶 SCXML〔定〕（R1、R2、R3）

```cpp
// npud.cpp：z-npud.scxml 的程式全部在這裡
ZT_CHART("z-npud.scxml")                              // 原文放進 ELF 的 .zeton.scxml
class npud {                                          // 一張圖一個 class
    Queue queue;                                      // 這張圖自己的資料
  public:
    ZT_ENTER(npud, inferencing) { queue.start(); }    // 進入 state
    ZT_EXIT (npud, inferencing) { queue.stop(); }     // 離開 state
    ZT_ON   (npud, idle, tensor_ready) { ... }        // 走某條轉移
};
int main() { return zt::run<npud>(); }                // 等 IPC／訊號 → 變成事件 → 推動狀態圖
```

- **直譯器只有 z-init 帶〔定〕**（2026-12-23），其他服務共用它那一份，做法見 §10.7。圖仍由各服務自己跑，只是程式碼不用各放一份。loader 和核心例外：它們在 z-init 起來以前就要跑圖，各留自己的一份。
  - 現在的 kernel 綁定只有「進入 state」（`ZETON_STATE_ACTION`）。這裡要補「離開」和「轉移」兩種。
- **一張圖 = 一個 class = 一個檔案〔定〕**（2026-12-25 使用者決定；⬜ 程式還沒改）。查一張圖的程式只要開一個檔。
  - 圖上每個 state 的函式都是這個 class 的成員，不能跑到別的 class。圖自己的資料也放在裡面，不放全域變數。
  - class 名稱就是圖名（去掉開頭的 `z-`，`-` 寫成 `_`），檔名跟著它：`kernel.scxml` → `class kernel`、`kernel.cpp`。
  - **可以呼叫別的 class，但只能當工具用**：例如 `kernel::memory()` 呼叫 `mm::audit()`。工具不送 event、不換 state、不知道自己在哪張圖裡；要送什麼 event，由 state 的函式看結果決定。state 的函式不能只是把整件事轉手給別的 class。
  - 同一張圖要跑好幾份時（`z-service`、每個分區、每張網路卡），一份圖就是一個物件，資料不會混在一起。
  - 核心、loader、服務都一樣。`kmain.cpp` 只留狀態圖載入前的步驟。
- **函式名稱就是 state 名稱〔定〕**（2026-12-25 使用者決定）。寫 `ZT_ENTER(圖, state)` 就同時定義函式、取好名稱、登記給直譯器：

| 寫在 class 裡 | 函式名稱 | 什麼時候執行 |
|---|---|---|
| `ZT_ENTER(kernel, memory)` | `kernel::memory()` | 進入 state |
| `ZT_EXIT(demo, work)` | `demo::work_exit()` | 離開 state |
| `ZT_ON(demo, idle, number_back)` | `demo::idle_on_number_back()` | 走這條轉移 |

  - 名稱裡的 `-`、`.` 寫成 `_`。核心原本的 `ZETON_STATE_ACTION(kernel, memory, st_memory)` 要拿掉，也因此補上離開和轉移兩種。
  - 同一個 state 綁兩次，編譯就失敗。名稱打錯、圖上沒有的，由 `scxml-check` 在建置時擋下來；**`kernel.elf` 和 loader 也要檢查**（現在只檢查服務）。
  - 當機紀錄、GDB、反組譯看到的就是 `kernel::memory()`，一眼知道是哪張圖的哪個 state。
  - 沒有對應函式的 state 是正常的：它只等事件。
  - **state 改名，函式也要一起改名**，這是「只改圖」的例外。
  - **state 不能用 C++ 的保留字**（`using`、`default`、`new`……），`scxml-check` 要擋。現有的只有 `z-demo` 的 `using`，改成 `calling`。
  - 已用 clang 試過：成員函式照樣能放進自己的 `.zeton.text.<圖>.<state>` section，登記表能指到它，三個架構都編得過。g++ 編得過但登記表的排列不同，不能照同一種方式讀；主機端測試要用到登記表時要另外處理。
- **內建原文**：建置時放進 ELF 的 `.zeton.scxml` section。
- **載入時更換**：開機檔裡有 `services/<名稱>.scxml` 時，z-init 把它以唯讀 Frame 交給服務，優先使用。解析失敗，或圖上缺了程式必要的 state，就退回內建的，並回報原因。執行中更換沿用現有的「先載入新的、成功才取代」。
- **建置時檢查**：`os/tools/scxml-check` 比對圖和程式的綁定。綁了圖上沒有的 state 或事件是錯誤；圖上有、程式沒綁的只提醒（那個 state 可能本來就沒有動作）。
- **五個停點**：收到事件、離開 state、走轉移、進入 state、每個可執行動作之前。位置和現有 trace 的紀錄種類相同。
  - 直譯器在停點看一下狀態頁裡的除錯欄位，符合就執行中斷點指令，變成種類 3 的故障 IPC。沒開除錯時只多一次讀取和比較。
  - 階段一做到「z-init 能設一個停點並讓它繼續」；完整的介面由階段二的 z-debugd 接到現有的 SCXML 編輯器和除錯中心。

### 10.3 狀態頁：當在哪個 state〔定〕（R7）

- 每個服務一頁：自己可寫，z-init（之後還有 z-debugd）唯讀。除錯設定放另一頁，方向相反：z-init 可寫、服務唯讀。
- 內容：目前的 state 集合（64 位元，和直譯器的 `configuration()` 一樣）、正在處理的事件、停點種類、轉移序號、心跳。由直譯器自動更新，寫服務的人不用管。
- 服務故障時，z-init 用兩個來源判斷位置：
  1. 狀態頁：當時在哪些 state、處理哪個事件。
  2. 故障的 PC 查那支程式的 statemap：實際停在哪個 state 的程式碼。每支服務建置時也產生自己的 statemap。
  - 兩者不一致時兩個都印。狀態頁是服務自己寫的，壞掉的程式可能寫壞它，所以只當線索。
- 印出來像這樣：`[z-init] z-npud 故障：頁故障 讀 0x0  在 z-npud.inferencing（事件 tensor.ready）  第 2 次`

### 10.4 螢幕看板（R5）

- z-init 拿到 framebuffer 後畫一張表：每支服務一行，有名稱、目前的 state、處理過的事件數、重啟次數；顏色分正常、重啟中、放棄。最下面是最近幾行日誌。
- 資料直接從狀態頁讀，不用打擾服務。一秒更新 10 次，只重畫有變的行。
- 字型用 loader 現有的 `font.h`。沒有 framebuffer 時，每次狀態改變印一行到序列埠。
- 階段二有了 z-gfx 服務，看板就變成它的一個用戶端。

### 10.5 重啟服務與主／備 z-init〔定〕（R9、R10）

**重啟服務**：故障 IPC → z-init 記錄位置和次數 → `Revoke` 那支服務的 Untyped（整個位址空間、執行緒、頁框一次回收）→ 從原檔重新建立。不在原地重設暫存器，因為全域變數可能已經壞了。30 秒內故障超過 3 次就停止重啟、看板標成放棄（和現有 supervisor 的上限一致）。

**兩隻 z-init**：

```mermaid
sequenceDiagram
  participant A as z-init A（主）
  participant K as 核心
  participant B as z-init B（備）
  A->>K: 用同一份 z-init.elf 建立 B，共用 CNode
  loop 平常
    A->>A: 監督服務、更新心跳
    B->>B: 每 100 ms 醒來看 A 的心跳
  end
  A--xK: A 故障（或心跳停 500 ms）
  K->>B: 故障 IPC（B 是 A 的故障端點）
  B->>K: Suspend A
  B->>B: 核對服務表，隔離可疑的服務，成為主
  B->>K: Revoke A 的記憶體，建立新的備援
  B->>K: 有了新備援，才重建被隔離的服務
```

- 主、備**共用同一張 CNode**，所以 A 做出來的權能 B 本來就拿得到，不用同步；位址空間各自獨立，A 的野指標碰不到 B。
- **B 的優先權比 A 高一級**：A 卡在迴圈裡不放 CPU 時，B 才醒得來。B 平常都在睡，不占時間。執行緒不能給別人比自己高的優先權，所以核心以最高級啟動 A，A 用同一級建立 B，再把自己降一級；接手時 B 也照同樣順序做。
- **先 `Suspend` 再接手**：A 如果只是卡住而沒死，也不會出現兩個主控。
- 服務表（有哪些服務、用哪些格、重啟幾次）放在主、備共享的頁，每次修改分「準備」「完成」兩步寫，每筆各有檢查碼。B 接手時怎麼用這張表，見下面〈接手時的防護〉。
- 其他服務不受影響：它們的端點、記憶體切自別塊 Untyped，都還在。正在等 A 回覆的服務，在 A 被回收時收到 `Aborted`。函式庫只對標明「可以重送」的請求自動重送；其餘交給呼叫的人決定，因為 A 可能已經做了一半。
- 反過來，B 死了由 A 重建。兩隻同時死，核心送 `root.lost`，進 `degraded`。
- z-init 自己也由 SCXML 驅動，圖在 §10.8。

**接手時的防護〔定〕**（2026-12-23）

要防的是「同一個原因讓兩隻先後死掉」：主、備跑同一份程式、讀同一張服務表，A 若是被某一筆資料害死的，B 照做一遍也會死。

1. **表的內容不直接相信**。B 逐筆核對檢查碼和數值範圍；表裡只放編號和計數，不放指標。檢查碼只抓意外寫壞，內容合理但錯誤的資料抓不到，所以還要第 3 點。
2. **格號不靠表**。每支服務依編號分到固定的一段權能格，名稱和原檔來自開機檔清單。某一筆壞掉時，B 仍然知道要回收哪些格、從哪個檔重建。
3. **可疑的先隔離，不立刻重做**。檢查碼不對，或停在「準備」的那一筆，就是可疑的。B 停住那支服務、看板標成「隔離」，其他服務照常。
4. **有了新的備援才重建**，而且只試一次。如果又害死主 z-init，下一隻接手的就把它標成「放棄」，不再碰。試過幾次在動手**之前**就先寫進表裡。
5. **共用 CNode 的風險**：A 用錯格號時，可能刪到 B 的權能，核心不會擋。函式庫把主、備各自的格劃成保留區，`Delete`、`Revoke`、`Move` 和 `Retype` 的目的格都先檢查範圍。這擋得住算錯格號，擋不住已經失控的 z-init；萬一兩隻都死，照樣進 `degraded`。

代價是被懷疑的服務會多停一段時間（等新備援建好）。A 不是在處理某支服務時死掉的話，沒有可疑的項目，所有服務都不受影響。

核心不需要為這些增加功能：用到的只有故障端點、`Suspend`、`SetTimer`、`Revoke`。

### 10.6 階段一的驗收項目

z-init 依序做完，看板和序列埠各顯示一行結果：

1. 從 `DebugPutc` 說話。
2. 切 Untyped，建立端點、執行緒；兩條執行緒 `Call`／`ReplyRecv` 一萬次，量平均。
3. 載入一支獨立的測試服務 `z-demo.elf`，跨位址空間 IPC；`z-demo` 由自己的 SCXML 驅動。
4. `z-demo` 在某個 state 裡讀空指標 → z-init 報出正確的 state 和事件，重啟它，其他執行緒照常。
5. 使用沒有的權能、超過的權利 → 拿到錯誤碼。
6. `Revoke` 後記憶體可以重用，重啟 `z-demo` 1000 次用量不變。
7. 計時器、一條裝置中斷（主控台 UART 收字）走到使用者空間。
8. 開機檔換一份 `z-demo.scxml`，不重新編譯就改變流程；換成壞掉的檔案會退回內建的。
9. 在 `z-demo` 的進入、離開、事件、轉移各停一次，再繼續。
10. 讓主 z-init 故障一次、卡住一次 → 備援都接手，`z-demo` 沒有被重啟，之後又有新的備援。
11. `z-demo` 進入某個 state 時用 `<invoke>` 叫起另一支測試服務，離開就收掉，重複 1000 次用量不變；讓 `z-demo` 當掉，被叫起來的那支也一起收掉。
12. 共用的直譯器：`z-demo` 的檔案裡沒有直譯器；寫共用的那幾頁會故障，而且只有 `z-demo` 停；介面版本不合的服務被拒絕，並印出原因。
13. z-init 由自己的 SCXML 驅動：序列埠印得出它經過的 state；換一份壞掉的 `z-init.scxml`，退回內建的並照常開機。

### 10.7 共用的直譯器〔定〕（2026-12-23）

像 Windows 的 DLL：程式碼只有一份，資料每支程式各有一份。

- **做法**：`os/libs/scxml` 另外連結成一個映像 `libscxml`，放在 z-init.elf 裡。z-init 啟動時抄進頁框，之後把同一批頁框映射進每支服務，**可執行、唯讀**。z-init 自己（主、備）也用這一份。
- **位址固定**：三架構都放在 `0x3F_0000_0000` 起的 2 MB，服務自己的程式不准用這一段。位址固定就不需要重定位，也不需要動態連結器。
- **怎麼呼叫**：映像開頭是一張表，有 magic、介面版本和每個函式的位址。服務只連結一個小標頭（`libs/service`），經這張表呼叫。
- **映像裡沒有可變資料**：狀態都在服務給的 `Arena` 裡，所以一支服務寫壞自己的狀態不會影響別人。建置時檢查：映像裡有可寫的 section 就算失敗（RISC-V 的編譯器會把常數放進 `.sdata`，要一起併進唯讀段）。
- **頁框不屬於任何一隻 z-init**：切自另一塊 Untyped，格號固定。不然備援接手、回收舊的 z-init 時，所有服務的直譯器會一起消失。
- **版本**：服務說明裡寫著它要的介面版本，不合就不啟動，看板寫出原因。只在表的尾端加函式算相容；改了順序或結構就換版本。
- **故障要算在服務頭上**：PC 落在共用的那段時，查服務自己的 statemap 查不到，改用狀態頁說明停在哪個 state，並註明「在直譯器裡」。

代價：直譯器有錯，所有服務都會碰到。所以它照舊要和 JS 版逐行對答案，並在主機端用 ASan／UBSan 餵壞掉的圖。

### 10.8 z-init 自己的 SCXML〔定〕（2026-12-23）

z-init 和其他程式一樣，流程畫在圖上，程式只補每個 state 的動作。用兩種圖：

| 圖 | 幾份 | 管什麼 |
|---|---|---|
| `z-init.scxml` | 每隻 z-init 一份 | 自己的角色：主、備、接手、建立備援 |
| `z-service.scxml` | 它照顧的每支服務各一份 | 那支服務的一生：等待、啟動、執行、故障、重啟、放棄 |

分開的理由：好幾支服務可能同時在不同階段，畫在同一張圖裡會變成一大堆組合。看板上每支服務的「正常、重啟中、隔離、放棄」就是它那份 `z-service` 目前的 state。

**`z-init.scxml`**

```xml
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" name="z-init" initial="boot">
  <state id="boot"> <!-- 開機：讀 InitInfo、服務清單 -->
    <transition event="role.primary" target="primary"/> <!-- 當主的 -->
    <transition event="role.standby" target="standby"/> <!-- 當備援 -->
  </state>
  <state id="standby"> <!-- 待命：每 100 ms 看主的心跳 -->
    <transition event="peer.fault peer.stalled peer.handover" target="takeover"/> <!-- 主的當掉／卡住／交棒 -->
  </state>
  <state id="takeover" initial="suspend"> <!-- 接手 -->
    <state id="suspend"> <!-- 停住舊的：不會有兩隻同時作主 -->
      <transition event="done" target="check"/> <!-- 停住了 -->
    </state>
    <state id="check"> <!-- 核對服務表：可疑的先隔離 -->
      <transition event="done" target="reclaim"/> <!-- 核對完 -->
    </state>
    <state id="reclaim"> <!-- 回收舊的：收回它的記憶體 -->
      <transition event="done" target="primary"/> <!-- 接手完成，變成主的 -->
    </state>
  </state>
  <state id="primary" initial="backup"> <!-- 當主的 -->
    <state id="backup"> <!-- 建立備援：再叫起一隻 z-init -->
      <transition event="done" target="services"/> <!-- 備援好了 -->
      <transition event="error.*" target="alone"/> <!-- 建不出來 -->
    </state>
    <state id="services"> <!-- 啟動服務：啟動還沒跑的、重建被隔離的 -->
      <transition event="done" target="supervise"/> <!-- 都啟動了 -->
      <transition event="peer.fault peer.stalled" target="backup"/> <!-- 備援當掉／卡住 -->
    </state>
    <state id="supervise"> <!-- 監督：平常都停在這裡 -->
      <transition event="peer.fault peer.stalled" target="backup"/> <!-- 備援當掉／卡住 -->
    </state>
    <state id="alone"> <!-- 沒有備援：照樣監督，10 秒後再試 -->
      <transition event="retry" target="backup"/> <!-- 10 秒到了 -->
    </state>
  </state>
</scxml>
```

**`z-service.scxml`**

```xml
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" name="z-service" initial="adopt">
  <state id="adopt"> <!-- 從哪裡開始：看服務表，第一次開機還是接手來的 -->
    <transition event="table.new" target="waiting"/> <!-- 第一次開機 -->
    <transition event="table.running" target="running"/> <!-- 接手，服務正常 -->
    <transition event="table.suspect" target="quarantined"/> <!-- 接手，紀錄可疑 -->
    <transition event="table.gave_up" target="gave_up"/> <!-- 之前就放棄了 -->
    <transition event="table.off" target="off"/> <!-- 沒有啟動過 -->
  </state>
  <state id="off"> <!-- 不啟動：沒人叫它（invoke 才啟動的） -->
    <transition event="cmd.start" target="waiting"/> <!-- 有人叫它 -->
  </state>
  <state id="waiting"> <!-- 等待：等 after 寫的那幾支 -->
    <transition event="deps.ready" target="starting"/> <!-- 前面的好了 -->
    <transition event="cmd.stop" target="off"/> <!-- 不用了 -->
  </state>
  <state id="starting"> <!-- 啟動：從原檔建立，5 秒內要 ready -->
    <transition event="ready" target="running"/> <!-- 服務說準備好了 -->
    <transition event="fault" target="inspecting"/> <!-- 當掉了 -->
    <transition event="error.* timeout" target="stopping"/> <!-- 建不起來／5 秒沒好 -->
    <transition event="cmd.stop" target="retiring"/> <!-- 不用了 -->
  </state>
  <state id="running"> <!-- 執行中 -->
    <transition event="fault" target="inspecting"/> <!-- 當掉了 -->
    <transition event="cmd.restart" target="stopping"/> <!-- 要求重啟 -->
    <transition event="cmd.stop" target="retiring"/> <!-- 不用了 -->
  </state>
  <state id="inspecting"> <!-- 查看故障：記下停在哪個 state；有 z-debugd 就等它抄現場 -->
    <transition event="debug.hold" target="held"/> <!-- 有人在看 -->
    <transition event="debug.done timeout" target="stopping"/> <!-- 抄完現場／等太久 -->
    <transition event="cmd.stop" target="retiring"/> <!-- 不用了 -->
  </state>
  <state id="held"> <!-- 停給 GDB 看：也可以直接重啟 -->
    <transition event="debug.resume" target="running"/> <!-- 繼續執行 -->
    <transition event="debug.done cmd.restart" target="stopping"/> <!-- 看完了／要求重啟 -->
    <transition event="cmd.stop" target="retiring"/> <!-- 不用了 -->
  </state>
  <state id="stopping"> <!-- 回收：驅動先停裝置，再回收記憶體，算次數 -->
    <transition event="done" target="starting"/> <!-- 收好了 -->
    <transition event="limit error.*" target="gave_up"/> <!-- 30 秒內超過 3 次／收不回來 -->
  </state>
  <state id="retiring"> <!-- 收掉：不再啟動 -->
    <transition event="done" target="off"/> <!-- 收好了 -->
    <transition event="error.*" target="gave_up"/> <!-- 收不回來 -->
  </state>
  <state id="quarantined"> <!-- 隔離：接手時可疑的，先停住，有了新備援才重建 -->
    <transition event="backup.ready" target="stopping"/> <!-- 有新備援了 -->
  </state>
  <state id="gave_up"> <!-- 放棄：30 秒內超過 3 次，等人處理 -->
    <transition event="cmd.restart" target="stopping"/> <!-- 手動救回 -->
  </state>
</scxml>
```

- **動作送事件、圖決定去向**，和 `kernel.scxml` 相同。例如 `stopping` 的動作回收記憶體、算次數，30 秒內超過 3 次就送 `limit`，否則送 `done`。
- **事件從哪裡來**：故障 IPC、心跳檢查、計時器、服務說「好了」、z-debugd、z-shell 和 `<invoke>` 的請求，都先變成事件再推動圖。
- **計時器離開 state 就取消**。另外每次設定都帶一個編號，編號不對的到期訊號丟掉，免得上一次的 `timeout` 打到這一次。
- **不會漏掉故障**：一次只收一則、處理完才收下一則。故障的服務本來就停著等回覆，所以排隊的是 IPC，不是直譯器那 32 格的佇列。

**和一般服務不同的地方**：

1. **跑圖之前有一小段手寫程式**：把共用的直譯器（§10.7）映射好、準備記憶體。直譯器是 z-init 自己帶的，這段不可能用圖來跑，越短越好。
2. **備援一律用內建的圖**。`services/z-init.scxml`、`services/z-service.scxml` 可以換，但只有開機的第一隻主 z-init 會用；備援和接手後都用內建的。不然一張壞圖會先後害死兩隻。看板要標明現在用哪一份。
3. **必要的 state 都要在**，少一個就不用外部那份。
4. **圖的位置不是事實**，服務表才是。接手的那隻不讀舊主的圖走到哪，每支服務都從 `adopt` 開始，依服務表重新判斷。
5. **不能停在中斷點**：停住主 z-init 會讓備援接手，所以五個停點在 z-init 裡關掉。要一步一步看，用模擬器停整台機器。
6. 狀態頁照樣有，備援讀得到。主 z-init 當掉時印出它死在哪裡，例如 `[z-init] 主 z-init 故障：在 primary.services（z-blkd.starting）`。

**已驗證**（2026-12-23）：兩張圖用 `libs/scxml` 在主機端跑過 23 種情境（開機、當掉、卡住、交棒、建不出備援、超過次數、GDB 停住、`<invoke>` 叫起與取消……），另外各餵 200 輪、每輪 300 個隨機事件，沒有錯誤，隨時都剛好在一個 state。驗的是圖的走向。每份圖約 17 KB 記憶體，20 支服務約 340 KB。

**已實作**（2026-12-23）：圖和上面一樣，動作在 `services/init/main.cpp`（角色）和 `life.cpp`（服務）。`after` 在階段二 P0 補上了。還沒有的：z-debugd 的 `debug.*`（目前自己看完就往下走，只有停點會進 `held`）、`peer.handover`。備援的兩種圖在接手以前就先載入好，真的要接手時能失敗的事比較少。

階段二的服務換版（階段二 §4.4）在 `z-service.scxml` 上加 `check`、`trial`、`rollback`；熱更新另有 `z-update.scxml`。

### 10.9 實作時的決定（S7、S8，2026-12-23）

- **服務清單提前做**：`services.xml`（階段二 §4.1）的名稱、優先權、`start="invoke"`、`<invoke to>` 四項已經能用，因為 `<invoke>` 需要知道誰能叫誰。`send`、`after` 在階段二 P0 補上；`need` 在 P1 補上（目前認得 `console`、`trace`、`klog`）；`call` 還沒有，寫了會說看不懂並改用內建清單。
- **事件先經 z-init 轉送**：每支服務和 z-init 之間各有一對事件通道，`#_parent`、`#_<id>` 由 z-init 轉。服務之間直接的通道是階段二 P0（2026-12-24 完成）：`<send target="#z-x">` 不經過 z-init；清單上沒有就收到 `error.communication`。
- **執行緒物件留著重用**：備的要是 63 級，但主的只有 62，照規則設不出比自己高的。所以重建備援時只換位址空間和暫存器，不重建執行緒物件；它的優先權是第一隻還在 63 級時設的。
- **「卡住」用醒來的次數算，不看時鐘**：備的連續 5 次醒來（約 500 ms）都沒看到心跳才接手。整台機器被暫停時不會誤判。
- **核心加了兩件事**：開機檔的頁框交給 z-init；「z-init 沒了」改成共用 root 權能表的執行緒**全都**停了才算。那時核心印出沒人處理的故障、把主控台的中斷線收回來，再進 `degraded`。
- **驗收每次開機都做**：`services/init/accept.cpp` 真的把 `z-demo` 弄壞、把自己弄死，共 61 項（含原有的 34 項；第 47–51 項是階段二 P0 加的、第 52–54 項是 P1 加的）。平常重啟 50 次、隨機弄死 20 次；開機檔有 `services/stress` 時做 1000 次、300 次。
- **隨機注入故障不用模擬器**：由備的在隨機的時間點醒來，把主的執行緒改到壞掉的位址。備的優先權比較高，主的一定停在任意一條指令上，所以在 QEMU 三架構都能測。

寫一支服務：一張圖、`ZT_ENTER`／`ZT_EXIT`／`ZT_ON`、`main`，再到 `CMakeLists.txt` 加一行 `zeton_service(…)`、`services.xml` 加一筆。範例是 `services/demo`。

## 11. 架構介面

`kernel/include/zeton/arch.h` 擴充成下面這組。`kernel/core/` 不准出現 `#if` 架構判斷。

```cpp
namespace zeton::arch {
// 主控台（現有）
void early_console_init(const PlatformInfo&);
void early_console_putc(char);

// 開機
void cpu_init();                            // 向量、GDT/TSS、保護功能（SMEP/SMAP/PAN）
struct Features { uint16_t asid_bits; bool pan, smep; };
const Features& features();

// 頁表
using Pte = uint64_t;
enum class MemKind : uint8_t { Normal, Device, WriteCombine };
struct Prot { bool r, w, x, user, global; MemKind kind; };
constexpr int kLevels = /* x86 4、ARM 4、RISC-V 3 */;
Pte  make_leaf(uint64_t pa, int level, Prot);
Pte  make_table(uint64_t pa);
bool pte_present(Pte); bool pte_is_leaf(Pte, int level); uint64_t pte_pa(Pte);
void init_user_root(Pte* root);             // x86、RISC-V：抄核心半部
void activate(uint64_t root_pa, uint16_t asid);
void tlb_invalidate(uint16_t asid, uint64_t va);
void tlb_flush_all();

// 執行緒
struct Context;                             // 暫存器現場，放在 TCB 開頭
void     ctx_init_user(Context&, uint64_t pc, uint64_t sp, uint64_t arg);
uint64_t ctx_get_mr(const Context&, int i); // i = 0 是 tag
void     ctx_set_mr(Context&, int i, uint64_t);
[[noreturn]] void return_to(Context&);

// 中斷與時間
void     irq_init(const PlatformInfo&);
void     irq_mask(uint32_t); void irq_unmask(uint32_t);
uint64_t now();                             // 時鐘的原始值
void     set_alarm(uint64_t deadline);
void     wait_for_interrupt();
[[noreturn]] void halt_forever();
[[noreturn]] void reboot();
}
// 各架構的 entry.S 呼叫 core 的這三個：
extern "C" void trap_syscall(arch::Context*);
extern "C" void trap_irq(uint32_t irq);     // kTimerIrq 是特別值
extern "C" void trap_fault(arch::Context*, const FaultInfo*);
```

**新增與改動的檔案**

| 位置 | 內容 |
|---|---|
| `kernel/core/{early,mm}.cpp` | 暫時頁表；開機頁框、正式頁表（S1 完成）、map／unmap |
| `kernel/core/selftest.cpp` | 故意犯錯的 `test_*` state，平常進不去；測試換掉 `kernel.scxml` 才會用到（S1 完成） |
| `kernel/arch/*/include/zeton/arch_pte.h` | 頁表項目格式（S1 完成） |
| `kernel/core/cap.cpp`、`cap_boot.cpp` | 權能的全部操作（不碰硬體，主機端可測）；開機時把剩下的 RAM 變成 Untyped（S3 完成） |
| `kernel/core/{thread,aspace,objects,syscall,init}.cpp` | 執行緒與排程、位址空間、物件的建立與銷毀、系統呼叫、啟動 z-init（S4 完成） |
| `os/include/zeton/abi.h` | 核心和使用者程式共用的約定（S4 完成） |
| `kernel/core/ipc.cpp` | Endpoint、快速與一般路徑、權能轉送、Reply 權能（S5 完成）；Notification、故障訊息（S6 完成） |
| `kernel/core/irq.cpp` | 中斷線交給使用者空間（S6 完成）；計時器在 `thread.cpp` |
| `kernel/core/{syscall,irq,elf,root}.cpp` | 分派、中斷、z-init 載入 |
| `kernel/core/trap.cpp`、`kernel/arch/*/irq.cpp`、`arch_context.h` | 例外與中斷的分派；中斷控制器、計時器；暫存器現場（S2 完成） |
| 改：`trace.cpp` | Register 送實體位址；裝置位址改走 MMIO 視窗 |
| 改：`framebuffer.cpp`、三個 `arch.cpp` | 位址不能再寫死成實體位址 |
| 改：`kmain.cpp`、`kernel.scxml` | §4.3、§4.4；idle 迴圈變成 `bdm` |

## 12. 測試

| 層 | 做法 | 抓什麼 |
|---|---|---|
| 主機端 | `os/kernel/test/host/run.sh`：純邏輯（Untyped、權能串列、排程、IPC 狀態機）用主機 clang 加 ASan／UBSan 編譯；隨機操作序列，每步檢查 §7.2 的不變量。IPC（`ipc_test.cpp`）另外檢查佇列、誰欠誰回覆、每則訊息只收到一次而且內容和 badge 正確；訊號不多不少、計時器不提早、故障後繼續時暫存器和當時一樣 | 邏輯錯、記憶體錯 |
| 對答案 | 同一串隨機 IPC，Fastpath 開和關結果要一樣；執行緒狀態和 `thread.scxml` 直譯結果一樣；有 PCID 的 TLB 模型裡，正在用的位址空間不能查到舊的翻譯 | 快速路徑的捷徑錯、該清的 TLB 沒清 |
| 模擬器 | `node --test`：網頁版三架構，螢幕看板從像素認回文字；vm-native：RISC-V、ARM64 | 三架構回歸，每次 commit 跑 |
| Bochs | `os/scripts/test-bochs.sh`：x86_64，兩種有 PCID 的 CPU，不經過 UEFI loader | CR3、CR4 用錯。它的 TLB 不分編號，該清沒清抓不到 |
| QEMU＋EDK2 | `os/scripts/test-qemu.sh`：三架構無畫面開機，檢查序列埠；另有 `-cpu max`、GICv2、`acpi=off`（DTB），多顆 hart（開機的不一定是 0），共 9 種；每個架構再加「載入位址被占用」、權能、沒有 z-init、7 種 kernel 犯錯、6 種模組犯錯；每個架構還有：重啟 1000 次＋隨機弄死 300 次、兩隻 z-init 都死、換狀態圖、換成壞掉的狀態圖、壞掉的 `services.xml`、換掉 z-init 自己的兩張圖（好的、壞的）；再加 x86_64 從 USB 開機並把日誌存回去的 3 種，合計 81 種。正常開機的情境都要 z-init 的 61 項檢查全過，少一項也算失敗；按兩次鍵，兩次都要走到 z-init（第二次才看得出中斷線有沒有放開）。開到 idle 的還會量 QEMU 有沒有真的睡、按鍵中斷有沒有進來 | 真韌體的記憶體地圖；SMAP、PAN、ASID 真的打開時的錯（QEMU 的 TCG 沒有 PCID） |
| 故意改壞 | 把關鍵檢查拿掉（權利、W^X、清 TLB、清零），對應的測試必須失敗 | 測試本身沒用 |

- 主／備 z-init：在主 z-init 執行的任意指令處注入故障（用模擬器的指令計數選點，隨機幾百個位置），每次備援都要能接手、服務表一致。
- 服務表：隨機改壞幾個位元，B 要能接手，只隔離那一筆；另外做一支「每次重建都害死主 z-init」的服務，最後要標成放棄，系統不能進 `degraded`。
- z-init 的結果用固定格式印到序列埠（`ok 3 - cross-aspace call`），測試程式只認這個格式。
- **測不到的**：cache 維護、記憶體排序、真正的速度、ARM 和 RISC-V 真的 TLB 在有 ASID 時的行為（只有模型測過；x86 的 PCID 已在實機跑過 z-init 的檢查）。模擬器和 QEMU TCG 都不會暴露前兩項。要等 HVF、WHPX（x86）和 ARM 實機；在那之前相關程式要在註解寫明理由並單獨審查。

### 12.1 實機測試〔定〕

S6 做完就在一台 x86_64 PC 上用 USB 隨身碟開機，不等到 S9。中斷、計時器和韌體的記憶體地圖最容易在實機上出問題，越晚發現，要回頭改的東西越多。

- **要確認**：loader 讀得懂那台機器的 ACPI、kernel 載入或搬移成功、中斷控制器和計時器正常、z-init 的自我檢查全過、idle 真的睡。
- **準備**（2026-12-23 完成，步驟見 `docs/實機測試.md`）：很多 PC 沒有序列埠，所以日誌顯示在螢幕上，也寫進隨身碟。loader 沒有簽章，要先關掉 Secure Boot。
  - 日誌留在固定位址的 RAM，kernel 開完或出錯 20 秒後自己重開機，由 loader 寫成 `\Zeton\logs\log-NN.txt`。只有 ESP 上有 `\Zeton\logs` 目錄時才這樣做。
  - RAM 在重開機後還在，是多數機器的行為，不是保證；不行的機器靠拍照。
  - QEMU 測試用同一個 USB 映像走完整個流程：正常、kernel 出錯、沒有序列埠。
- **已知會開不起來**：韌體開了 5 層分頁的機器（§4.1）。
- 結果記下機型、韌體版本和日誌（或螢幕照片）。2026-12-23 使用者決定不等實機、先做 S7 和 S8；沒過的問題要在 S9 驗收前修好。
- x86 的 cache 由硬體維持一致，所以這一步**測不到** ARM 的 cache 維護，那部分仍要等 ARM 實機。

### 12.2 階段一驗收對照（S9，2026-12-23）

§1「做完的樣子」逐句對應到自動測試。「第 n 項」是 z-init 開機自我檢查的編號，三個架構在 QEMU 和模擬器都要全過。

| 做完的樣子 | 哪個測試 |
|---|---|
| kernel 建好自己的頁表 | QEMU 的 `-test_*`（寫程式碼、執行資料、空指標、堆疊爆掉都會故障）、`-occupied`；第 8、9 項 |
| 接管例外與計時器 | QEMU 的 `-mod_*`；第 13、29 項；idle 時 CPU 真的睡 |
| 把記憶體和硬體交給 z-init | 第 1、5、33 項；`-caps` |
| z-init 能建立執行緒和位址空間 | 第 7、14–17 項 |
| 用 IPC 互相呼叫 | 第 18–26 項；主機端的快慢路徑對答案 |
| 收硬體中斷 | 第 27、28、33 項；按兩次鍵都要走到 z-init |
| 每支程式由自己的 SCXML 驅動 | 第 35–37、41、43、44、55 項；`-chart`、`-badchart`、`-initchart`、`-badinit` |
| 當掉時只有它自己停，知道當在哪個 state，並重啟 | 第 38–40、42、46 項；`-stress` 重啟 1000 次 |
| z-init 自己也有備援 | 第 56–61 項；`-stress` 隨機弄死 300 次、`-bothdead` |
| 螢幕上看得到每支程式目前的狀態 | 模擬器測試從畫面像素認回看板的文字 |

**實機**（2026-12-24）：MacBook Air 2014 從 USB 開機，z-init 的 53 項檢查全過，而且用上了 PCID（`address space ids: 12 bits`），所以真的 TLB 在有編號時也走過這些檢查。8 GB 的 RAM 交出 8127 MiB。IPC 的實際時間見 §8.3。還沒量的：睡眠時的耗電。ARM、RISC-V 還沒有實機。

## 13. 實作步驟

每一步都是可以開機、測試全過的狀態，至少一個 commit。順序是 x86_64 → ARM64 → RISC-V 64，三個平台都達到標準才算完成。

| 步 | 內容 | 完成的標準 |
|---|---|---|
| S0 ✅ | 前置：BootInfo v2（四個寫入端）、loader 解析 ACPI／DTB、statemap 改 BigInt、vm-native 與網頁版 RISC-V 改 S-mode＋SBI 開機、QEMU 測試腳本 | 現有測試全過；三架構 `PlatformInfo` 在 QEMU 與模擬器都印得對 |
| S1 ✅ | 高位址 kernel、暫時與正式頁表、loader 可搬移 | 原有畫面和模組照舊；寫 .text、執行 .data 會故障；載入位址被占用也能開 |
| S2 ✅ | 例外、中斷控制器、計時器、`bdm` 可中斷、模組故障接 supervisor | 故意讓 gfx 的動作讀空指標，看到 `模組.state` 並自動重新載入；idle 時 CPU 真的睡 |
| S3 ✅ | 權能、Untyped、CNode、Retype、Revoke | 主機端隨機測試一百萬步無錯 |
| S4 ✅ | 執行緒、排程、使用者模式、z-init.elf | z-init 從使用者空間印出第一行；使用者程式碰不到核心位址 |
| S5 ✅ | Endpoint、一般路徑、Fastpath、權能轉送 | §10.6 第 1、2、5 項；開關 Fastpath 結果一樣 |
| S6 ✅ | Notification、故障 IPC、執行緒計時器、中斷到使用者空間 | 第 7 項 |
| 實機 ✅ | S6 之後：x86_64 PC 用 USB 開機（§12.1） | 開到 idle，z-init 自我檢查全過 |
| S7 ✅ | 服務框架：程式自帶 SCXML、狀態頁、停點、`scxml-check`、載入獨立 ELF、重啟服務、看板；服務表從這一步就用 §10.5 的格式（檢查碼、固定格號）；共用的直譯器（§10.7）；直譯器支援 `<invoke>`（§8.7），和 JS 版逐行對答案；`z-init.scxml`、`z-service.scxml`（§10.8，還沒有備援，走 `alone`） | 第 3、4、6、8、9、11、12、13 項；螢幕看得到每支程式的 state |
| S8 ✅ | 主／備 z-init、接手時的防護（`z-init.scxml` 的 `standby`、`takeover`、`backup`） | 第 10 項＋隨機注入故障＋改壞服務表 |
| S9 ✅ | 補上 PCID／ASID；驗收：三架構 × 全部平台、量指令數、更新文件 | §1 的「做完的樣子」逐項有測試 |

順序的理由：S0 沒做，S1 之後除錯會看到錯的 state 名稱；S2 排在權能之前，因為後面每一步出錯都靠它印出位置。S3 幾乎不碰硬體，可以和 S2 平行做。

## 14. 待確認

目前沒有。已解決的：

- **網頁版 RISC-V**：已換成 vm-native 的 C 核心編成的 WebAssembly（2026-12-22 決定、12-23 完成；`emulator/native/riscv64/`）。平台建立時給 `sbi: true` 就有內建 SBI。
- **程式裡的 `wuji`**：全部改成 `zeton`（2026-12-22）。
- **SCXML 直譯器放哪裡**：使用者要求每支程式自帶 SCXML、建置時放進執行檔，所以圖由每支程式自己跑。2026-12-23 改成程式碼只由 z-init 帶一份、大家共用（§10.7），取代原本的「每支程式各帶一份」。
