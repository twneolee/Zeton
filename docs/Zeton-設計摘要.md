# Zeton 無極（AI 原生微核心作業系統）— 設計摘要與建置總覽

> 整合四份來源，後續工作以這份為基準：
> - 早期在 Google AI 模式的設計推演（系統暫名 ZeroN）：`docs/Zeton-設計推演-GoogleAI對話.md`
> - 後續的 Google AI 對話（Z-OS）整理出的需求與取捨：`docs/Zeton-設計推演-2-Z-OS對話整理.md`
> - 「新作業系統建置」對話的原始設計，以及之後各對話的決策
> - J.A.R.V.I.S 版本庫（main）的實際進度
>
> 階段一（微核心原型）的詳細設計：`docs/Zeton-階段一-微核心原型設計.md`
> 階段二（服務骨架與除錯網）的詳細設計（草稿）：`docs/Zeton-階段二-服務骨架與除錯網設計.md`
> 階段三（AI 層）的設計大綱：`docs/Zeton-階段三-AI層設計.md`
> 多人使用（帳號、登入、從網路進來、AI 分人）的設計：`docs/Zeton-多人使用設計.md`
> 系統熱更新（換 z-init、換核心、存檔；A/B 只在開發版）的設計（草稿）：`docs/Zeton-系統熱更新設計.md`
>
> 最後整理：2026-12-25（階段一完成、階段二做到 P1；文件改由討論對話統一修改）。之前：2026-12-23（進度到階段一 S9、服務名稱定案為 `z-` 前綴、修正前後不一致的地方）。之前：2026-12-22（英文名改為 Zeton、QEMU 實測、階段一設計）；2026-12-15（推演的流程圖已轉成 SCXML，見 §5）。12-15 的重整：併入 ZeroN 推演（微核心分層、服務拓撲、z-debugd、ArchHal、開機時序、跨平台執行、只支援 64 位元），並把「設計目標」與「目前做到哪」分開寫。
>
> 標記：**✅ 已做**、**🔶 部分**、**⬜ 規劃**。設計目標與現況不同的地方，寫在 §13〈待定與差異〉。

---

## 0. 名稱與緣起

- **作業系統名稱：無極，英文名 Zeton**。
  - 沿革：NovaOS →（2026-12-14，和其他公開專案嚴重撞名）Wuji →（2026-12-22）Zeton。
  - 程式也在 2026-12-22 一起改完（命名空間、section、巨集、環境變數、ESP 路徑、檔名、畫面字樣）；手上有改名前的修改時，用 `tools/rename-zeton.mjs` 轉換。
  - 只有客體看得到的硬體身分（磁碟序號、EDID、USB 廠商字樣、ACPI OEM）仍是 Wuji：已裝好的 Windows 會把改掉的當成新硬體。
- 命名取自「無極生太極，太極生兩儀」：

| 名稱 | 哲學 | 在系統裡是什麼 | 程式裡 |
|---|---|---|---|
| 無極（Zeton） | 未分化、無邊際的本源（○） | 整個作業系統：極小的微核心，其他一切從它長出來 | 命名空間 `zeton`、`include/zeton/`、section `.zeton.*`、巨集 `ZETON_*` |
| 太極（Taiji） | 陰陽分化之始（☯） | AI 第三模型：平衡兩組 AI、決定誰監控誰訓練、熱抽換故障 AI | `os/ai/taiji/` |
| 陽（Yang）／陰（Yin） | 兩儀 | AI 群組 1／群組 2：監控與訓練，可以互換角色 | `os/ai/yang/`、`os/ai/yin/` |

- **「0 → N」的設計意涵**（來自 ZeroN 推演）：
  - **Zero（無）**：核心空間極度精簡、零冗餘，受信任運算基（TCB）最小。
  - **N（無極）**：使用者空間無限延伸，包括 Native（原生）、Neural（AI）和 Node（節點）。
- **標語**（候選）：*Zero Kernel Bloat. Infinite Edge Intelligence.*／始於無極，生生不息。
- **撞名提醒**：舊名 Wuji 在機器人硬體領域已有公司與工具（wuji-technology、wuji-cli），ZeroN 也撞名（zeron.sh）。Zeton 初步搜尋沒看到同名的作業系統，但有名字相近的 ZETA（BeOS 系的舊作業系統）；公開發佈前要再正式查商標。
- **相容**：NovaOS 時期的舊名稱（`NOVAOS_*`、`novaos-mcp`）已經全部移除。

## 1. 定位

- 長期認真的專案：從零打造作業系統，會公開發佈。
- **階段五以前都是一個人操作**（2026-12-26 使用者決定）：只有一個管理者，可以登入、從手機連回來、收通知。
- **多人使用**（2026-12-25 使用者決定，12-26 移到階段五）：輪流用一台、同時從網路用、多人共用 AI 都要。每個人有自己的一份程式和權能，核心不懂「使用者」。
- **以 AI 為核心的微核心系統**：開機後直接跑在硬體上，不依賴其他 OS。
  - AI 不是外掛在舊系統上，而是系統的第一公民：感測輸入、NPU 推論、情境記憶、自主 Agent 都在核心的權能邊界內運作。
- 目標硬體：
  - 邊緣 AI 裝置：ARM64、RISC-V 64 的 SoC，帶 NPU。
  - 一般 PC 與伺服器：x86_64。
- **只支援 64 位元**（見 §11）。
- 自我修復：模組或服務出錯時，系統要知道是哪個模組、在哪個 state、為什麼失敗，然後修正並重新載入（見 §6、§9）。

## 2. 核心技術選擇

| 項目 | 決定 |
|---|---|
| 核心語言 | C++（C++20，freestanding：無例外、無 RTTI）。ZeroN 推演建議 Rust，**沒有採用**，因為已有的 loader、kernel、SCXML 直譯器、工具都是 C++ |
| 架構 | 微核心（Microkernel）：核心只留 IPC、權能、排程、位址空間、中斷轉發；驅動、檔案系統、網路、AI 都在使用者空間的服務裡 |
| 模組行為 | 每個模組一張 SCXML 狀態圖，可熱重載（§5） |
| 開機 | 自寫 UEFI Boot Loader（遵循標準規範，可顯示圖示與文字），ESP 上的路徑是 `\Zeton\`；另有開機管理程式；只有 BIOS 的機器先經 DUET（§8） |
| 平台 | x86_64、ARM64（aarch64）、RISC-V 64；硬體差異關在 `arch/`（§4.6） |
| 位元 | **只支援 64 位元**：不做 32 位元版，也不跑 32 位元程式 |
| 工具鏈 | LLVM/clang + lld + CMake（≥3.20）+ Ninja |

## 3. 系統架構（設計目標）

白板版（含進度顏色與故障流程）：https://claude.ai/artifact/GLzyVsZciiwE1sJzmjGBzW

```mermaid
flowchart TB
    subgraph TOP ["使用者空間：AI 命名空間 & 跨平台相容層"]
        direction LR
        NS["Neural Translators<br/>/ai/vision/* · /ai/llm/reasoner · /ai/memory/context · /dev/actuator/*"]
        COMPAT["相容層<br/>Linux ELF · Windows PE · Mac Mach-O · 跨指令集轉譯"]
    end
    subgraph SRV ["使用者空間：核心服務（最小特權沙盒，各有 SCXML 狀態圖）"]
        direction LR
        S1["z-init（Root Task）"] --- S2["z-debugd"] --- S3["z-tensor-pool"]
        S4["z-hald"] --- S5["z-npud"] --- S6["z-assistd"] --- S7["z-actd"] --- S8["z-netd"]
        AI["太極／陽／陰<br/>AI supervisor"]
    end
    subgraph K ["核心空間（EL1 / S-mode / Ring 0）：Zeton 微核心"]
        direction LR
        K1["Fastpath IPC"] --- K2["Capability 權能"] --- K3["排程（Deadline 感知）"] --- K4["位址空間 / ASID"] --- K5["IRQ／例外轉發"] --- K6["SCXML 直譯器＋statemap"]
    end
    TOP <==> SRV
    SRV <==>|"Fastpath IPC（64 位元暫存器）+ Notification + 零拷貝共享記憶體"| K
    K <==>|"ArchHal：x86_64 / aarch64 / riscv64"| HW["硬體：CPU · NPU · DMA · 感測器 · 致動器 · 網路"]
```

### 3.1 核心空間（Zero 層）

- 只做五件事：IPC 轉發、Capability 驗證、排程、位址空間與頁表、中斷與例外轉發。另外有 SCXML 直譯器和 statemap，用來驅動模組狀態與除錯（§5）。
- **不放**驅動、檔案系統、網路堆疊、外部系統呼叫的轉換層，也**沒有常駐背景執行緒**：核心只在被呼叫時才動。過渡期的例外是 `bdm`（Boot Debug Monitor）：一條最低優先權的核心執行緒，跑還沒搬出去的 SCXML 模組。階段二模組搬完後，它只留在開發版跑開機流程，z-init 載入後就失效；出貨版沒有。
- 目標規模約 1.5 萬行以內。

### 3.2 核心服務（N 層）

以下服務清單來自 ZeroN 推演。程式名稱一律加前綴 `z-`（§13）。數字是啟動順序。

| 啟動序 | 服務 | 職責 | 權能邊界 | 出錯時 |
|---|---|---|---|---|
| 1 | z-init（Root Task） | 接收核心交出的全部記憶體與硬體資源，切分後建立其他服務、發放權能 | 一開始擁有全部；發完後降權為健康監控 | 不可崩潰；有主、備兩隻：主的死了由備援接手；兩隻都死時，開發版進 `degraded` 方便查問題，出貨版重開機 |
| 2 | z-debugd | 除錯與遙測（§9），**先於所有驅動啟動** | 序列埠、各服務的 TCB／位址空間檢視權（故障先到 z-init，再通知它）；出貨版可不啟動或鎖住 | 自己出錯就由 z-init 重啟 |
| 3 | z-tensor-pool | 零拷貝張量池：實體連續記憶體＋無鎖環形佇列，發共享頁框 | 只有指定記憶體區的映射權，不能碰硬體 | 重置佇列指標、重新授權 |
| 4 | z-actd | 即時安全致動（PWM、CAN bus），檢查物理安全邊界 | 只有致動器 MMIO；最高即時優先權 | **比 AI 早啟動**；心跳逾時就進入安全停機（Fail-safe） |
| 5 | z-hald | 感測器與 DMA 驅動（攝影機、IMU、LiDAR…） | 只有感測器 MMIO 與 IRQ | 由 z-init 在毫秒內熱重啟，不中斷推論與控制 |
| 6 | z-npud | NPU 推論排程，模型權重直讀（XIP／映射） | 只有 NPU MMIO、輸入張量唯讀；不能上網 | 單獨重置 NPU 再重啟 |
| 7 | z-assistd | AI 決策大腦：規劃、情境記憶、工具呼叫 | **完全沒有硬體權**，只能透過 IPC 與 Neural Translator | 失控或幻覺就隔離重啟，不會波及硬體 |
| 8 | z-netd | 網路、遙測、下載更新包（可選；更新由 z-init 主導，見 `Zeton-系統熱更新設計.md` §7） | 只有網卡 MMIO，與控制迴路隔離 | 斷網或被攻擊時，裝置仍能本地自主運作 |

- 一般用途的服務（z-gfx、z-netd、z-fsd、z-shell）、裝置探測（z-devd）和驅動（z-blkd、z-inputd、z-nicd、顯示卡）也是這一層的微服務，見階段二設計。
- 太極、陽、陰的程式名稱是 `z-taiji`、`z-yang`、`z-yin`。
- 每個服務都由自己的 SCXML 狀態圖驅動，也可以熱重載。
- z-init 也一樣：一張圖管自己的角色（主、備、接手），另外替它照顧的每支服務各跑一張圖（階段一設計 §10.8）。

### 3.3 AI 命名空間（Neural Translators）

- 概念借自 GNU Hurd 的 Translator（「一切皆可掛載翻譯器」），在這裡變成「一切皆智能節點」。
- 程式只要讀寫 `/ai/vision/detect`、`/ai/llm/reasoner`、`/ai/memory/context` 這類路徑，背後就會路由到本地 NPU 或雲端模型。
- 模型可以依電量和算力熱抽換，命名空間本身也是沙盒邊界。

### 3.4 端到端推論資料流（範例）

```
感測器 ─(1 DMA 直寫)→ z-tensor-pool 共享記憶體
   │(2 IRQ)                     │(4 零拷貝讀)
   ▼                            ▼
微核心 ─(3 Notification)→ z-hald ─(5 Fastpath IPC)→ z-npud ─(6 結果)→ z-assistd ─(7 指令)→ z-actd ─(8 MMIO)→ 致動器
```

## 4. 核心機制

### 4.1 IPC

- **控制面**：L4 風格的 Fastpath IPC，同步會合（rendezvous）。核心不排佇列、不配置記憶體、不拷貝資料。
- 短訊息直接放在暫存器裡：**1 個 tag ＋ 7 個 64 位元字**，共 64 bytes，剛好一條 cache line。
  - ARM64 用 x0–x7，RISC-V 用 a0–a7。
  - x86_64 用 rdi、rsi、rdx、r10、r8、r9、r12、r13（階段一設計 §8.1）。
- **非同步**：硬體中斷與事件轉成 Notification 訊號。
- **資料面**：大資料（張量、影像）一律走 z-tensor-pool 的零拷貝共享記憶體，IPC 只傳描述符。描述符內容是 buffer_id、offset、長度、shape、時間戳、旗標。
- 對照：Mach 的 port 佇列要配置緩衝、多次拷貝，所以不採用。

### 4.2 Capability 權能

- 每個服務只拿到它需要的權能（最小特權），例如：
  - MMIO 區段、IRQ、記憶體頁框
  - 別的服務的 endpoint
  - 除錯用的 TCB／位址空間檢視權
- z-init 是權能樹的根。
- 出貨版可以不發除錯權能（例如看硬體熔絲）；安全金鑰區不發給任何除錯服務。

### 4.3 排程

- Deadline 感知排程。即時服務（z-actd）的優先權最高。
- 核心本身沒有背景執行緒。

### 4.4 記憶體與位址空間

- 64 位元高半部（higher-half）核心：低位址給使用者空間，高位址給核心。
- 用 PAN／SMAP 防止核心誤讀寫使用者記憶體。
- 用 ASID 切換位址空間，不用每次刷整個 TLB。Fastpath IPC 頻繁在服務間切換，這點很關鍵。
- 映射時要分清 **Normal（可快取）** 和 **Device（MMIO，不快取、強排序）**：
  - z-tensor-pool 和 DMA 緩衝用 Normal，並搭配 cache 維護。
  - 驅動映射的硬體暫存器一律用 Device。

### 4.5 每個 SCXML state 對映 ELF 裡自己的 section（✅）

- section 命名：
  - 程式：`.zeton.text.<模組>.<state>`
  - state 私有資料：`.zeton.data.<模組>.<state>`
  - 模組 datamodel：`.zeton.model.<模組>`
- 巨集：`ZETON_STATE_TEXT / ZETON_STATE_DATA / ZETON_MODEL`（`os/include/zeton/state_section.h`）。
- `os/tools/statemap`（zeton-statemap）由 kernel.elf 產生 `kernel.statemap`（magic `ZSTM`）。kernel 用它把例外 PC 或存取位址對回「模組.state」。

### 4.6 ArchHal：架構差異只放在 `arch/`

- 只有 `kernel/arch/<架構>/` 處理架構差異，其他核心程式只看一組統一介面。
- 進入 C++ 核心主程式以後，三架構共用同一套程式。

| 能力 | aarch64 | riscv64 | x86_64 |
|---|---|---|---|
| 早期開機、頁表 | EL2→EL1、TTBR0/TTBR1 | satp（Sv39/Sv48） | 長模式、CR3（4/5 級） |
| 例外入口 | VBAR_EL1 | stvec | IDT |
| 中斷控制器 | GICv2/v3 | PLIC＋CLINT | APIC／I/O APIC |
| 計時器 | Generic timer | SBI timer／Sstc | APIC timer／TSC deadline |
| 叫醒其他核 | PSCI | SBI HSM | INIT-SIPI-SIPI |
| 硬體資訊 | DTB（或 ACPI） | DTB | ACPI |
| 早期主控台 | PL011 | NS16550（MMIO） | 16550（I/O port） |
| 單步除錯 | MDSCR_EL1.SS | Debug 模組／軟體斷點 | RFLAGS.TF |

介面要包含：
- 執行緒上下文：PC、SP、IPC 暫存器窗口、單步旗標
- 位址空間：map／unmap／activate、ASID
- 中斷：ack／eoi／mask
- 計時：deadline、now
- 叫醒其他核
- 第一次進入使用者空間
- 重開機

ZeroN 推演裡有一份 Rust 版的介面草稿，見推演紀錄〈雙架構並行設計〉。改寫成 C++ 時照同樣的分法。

## 5. 模組與狀態機（SCXML）

- **誰啟動**：核心只跑 `kernel.scxml` 開機、啟動 z-init，其他服務都由 z-init 載入（✅ P3-4）。
- 每個模組各有一份 statechart，從 `.scxml` 載入。修改 SCXML 後重新載入就能改變行為，不用重新編譯。
- 開機程式也由 SCXML 組成（✅）：
  - `os/boot/scxml/loader.scxml` 驅動 UEFI loader，ESP 上的 `\Zeton\loader.scxml` 優先。
  - `bootmgr.scxml` 驅動開機管理程式。
- 網路堆疊以 SCXML 建構與執行；進入核心後，各顯示卡驅動以微服務形式提供。
- **每支程式自帶 SCXML**：建置時原文放進執行檔，載入時可以換；寫程式只要補上每個 state 的內容（階段一設計 §10.2）。
- **除錯以 SCXML 為中心**：看 state、event、transition，而不是原始 PC。可以停在收到事件、離開、轉移、進入、每個動作之前；程式當掉時報出當在哪個 state。
- **流程以圖為準**（2026-12-25 使用者決定）：圖有變動，程式的流程和設計都要跟著改；最好只改圖、不改程式。
  - 只改圖就行：調換順序、改轉移的去向、拿掉一步、多等一個已經有的事件、加一個沒有動作的 state。
  - 要改程式：新的動作、沒有人會送的新事件、state 改名（動作是照名稱綁的）。
  - 規則寫在版本庫的 `CLAUDE.md`。
- **一張圖 = 一個 class = 一個檔案**（2026-12-25 使用者決定；✅）：state 的函式都是同一個 class 的成員，名稱就是 state 名稱，例如 `kernel::memory()`。別的 class 只能當工具呼叫（階段一 §10.2）。
- **先畫圖、驗過流程，再寫程式**（2026-12-25 使用者決定）：還沒做的服務先在 `docs/charts/` 有一張圖，用直譯器跑過才開始寫（`Zeton-階段二-服務流程圖.md`）。階段二要用的都畫完了；階段三的桌面（A11a：`z-win`、`z-desk`、`z-appd`、`z-fontd`）也先畫好、驗過了（2026-12-27）。
- **event 內外都能收，圖上寫法一樣**（2026-12-25 使用者決定）：轉移只看 event 名稱，不看是誰送的。
  - 內部：`<raise>`、`<send target="#_internal">`、直譯器自己的 `error.execution`。外部：別的服務的 `<send>`、中斷、時間到。
  - 內部的先處理，全部處理完才拿下一個外部的。現在的 state 不收的 event 會被丟掉，不會留到下一個 state。
  - state 的動作做完送的 `done`、`error.*` 算內部，一定比外面送來的先處理（✅，階段二 §4.2）。
  - 結果類的名稱只有自己和框架能送，別的服務不能假冒（階段二 §4.2）。
- **圖上的說明也在 `.scxml` 裡，工具要顯示出來**（2026-12-25 使用者決定；✅ 網頁版和桌面版都做好了）。SCXML Editor、SCXML Studio、模擬器的 SCXML 面板都一樣：
  - **怎麼對應**：和開始標籤同一行、緊接在後面的註解，就是那個 state 或轉移的說明。state 的「：」前面是中文名稱，後面是做什麼。轉移有好幾個 event 時，「／」照順序對應。其他位置的註解不算，照原樣留著。
  - **怎麼顯示：照 UML 狀態圖**（2026-12-25 使用者決定），白板也一樣：
    - **state 由上往下排成直列**（2026-12-25 使用者決定），順序照 `.scxml`。往下走的線在右邊，往回走的在左邊；說明擺在線旁邊，一個 event 一行，不壓到線。同一頁有好幾張圖時左右並排。自動排版和在 Zeton 螢幕上看的流程圖都照這個；使用者自己排過的位置不動。
    - 起點是黑點，結束是圓圈裡一個黑點。
    - state 是圓角方塊。最上面是名稱，接著是中文說明，再來是 `entry / 函式()`、`exit / 函式()`；不換 state 的轉移寫成 `event / 動作`，也放在格子裡。
    - 裡面還有 state 的，畫成大框包住小框。
    - 箭頭上是 `event（說明）`，說明用灰色小字；有條件時寫 `event [條件]`。
    - 旁邊放這張圖的 class：名稱、資料、函式三格。
    - 格子大小要把說明算進去；縮得很小時只留名稱。說明有開關可以關掉，預設打開。
  - **可以直接改**：在檢查器裡改說明，存檔寫回同一個註解；沒有註解的就新增在同一行。
  - **除錯時一樣看得到**：面板拿到的是 VM 記憶體裡的 `.scxml` 原文，註解本來就在裡面，格式不用改。
  - class 的資料和函式從 `os/` 的 C++ 原始碼抄（找 `class <圖名>`），沒有原始碼就不顯示那兩格。
  - 太大的圖一打開不縮到看不清楚，從作用中的 state 看起；按「適合」才是整張。使用者排過的位置如果因為格子變大而疊在一起，先重排成直列，但不存檔。
  - 沒有註解的圖，排法和顯示都和以前相同。直譯器照舊略過註解，不影響執行。
- 開機階段也用狀態圖觀察：模擬器的 StageObserver，見 §8。
- 編輯狀態圖：網頁的 SCXML Studio（在模擬器裡），或桌面版 **SCXML Editor**（`tools/scxml-editor`，見 §14.2）。
- 設計推演裡的流程圖、架構圖、循序圖、開機時序圖，都已轉成 SCXML：`docs/diagrams/`（19 張，原圖 `.mmd` 一起保留）。
- BootInfo magic：`ZETONOS1`。

## 6. AI 子系統

- **太極／陽／陰（supervisor 層）**：
  - 陽（群組 1）、陰（群組 2）同時運作，負責監控與訓練。
  - 太極平衡兩者；陰陽必要時互換角色。taiji 的狀態是 `yang_monitors`／`yin_monitors`，事件是 `taiji.monitor`／`taiji.train`（P3 起，原本是 `taiji.role.*`）。
- AI 模組可以熱抽換：故障時在執行期換上新的。
- **自我修復**流程：
  1. 偵測模組在哪裡、為什麼失敗（statemap＋z-debugd）
  2. 自行修正
  3. 重新載入
- **訓練只在需要時做**（節省能源），分兩個時機：
  1. 缺少需要的能力時自我訓練。
  2. 外部有強烈需求時訓練。
- **推論服務**：z-npud（NPU 排程）、z-assistd（決策沙盒）、Neural Translator（§3.3）。
- **分層模型**（依 2026 年的開放模型規模）：

| 層 | 模型規模 | 例子 | 放哪裡 |
|---|---|---|---|
| 反射層 | < 5 MB（TinyML、YOLO-n、MobileNet） | 避障、喚醒詞、異常震動 | 常駐 NPU，毫秒級 |
| 路由器 | 135M–600M 參數（INT4 約 80–450 MB） | SmolLM2-135M、Gemma 3 270M、Qwen 0.5B | 常駐記憶體：意圖路由、分類、工具派發 |
| 推理層 | 2B–4B 或雲端 | Gemma 4 E2B 等 | 複雜規劃時才按需載入，或經 z-netd 轉送 |

- **目前實作**（✅，規則式）：
  - 服務當掉由 z-init 立刻重啟；值班的陽或陰看現場，同一個 state 連續當掉就提案換回內建的圖。
  - z-init 檢查、試用 30 秒，又當掉就退回，並記住這份不行。
  - 之後換成真正的 AI 模型，事件介面不變。

## 7. 跨平台原生執行（⬜ 規劃）

新系統初期沒有軟體可用（生態冷啟動）。這個問題靠使用者空間的「個性化伺服器（personality server）」解決，**核心一行都不改**：

| 層 | 做法 | 對照 |
|---|---|---|
| Linux 相容（z-linux-shim） | 同指令集的 Linux ELF 直接以原生速度執行。它發出的系統呼叫（`svc #0`／`ecall`／`syscall`）由核心當成例外，轉給 shim 處理：`mmap` 改走 z-tensor-pool，`open("/dev/npu0")` 改走 `/ai/...`，`socket` 交給 z-netd | WSL1、L4Linux |
| Windows 相容（`z-wine`，原本叫 z-win-compat） | 把 Wine 開起來、給它權限；PE 的載入和 Win32 API 由 Wine 做（建議，§7.1） | Wine |
| Mac 相容（z-mac-compat，2026-12-26 加入） | 在使用者空間解析 Mach-O，把 Darwin 的系統呼叫和框架轉成 Zeton 的 IPC。**最難，排最後**：先做命令列程式；視窗程式要自己重做 Apple 的框架。不放 Apple 的檔案 | Darling（Linux 上的同類專案） |
| 跨指令集（選配） | 動態二進位轉譯，例如 x86-64 程式跑在 ARM64／RISC-V 上 | Box64、FEX、Rosetta 2 |

- 每個相容環境各自是一個 Capability 沙盒，可以並行，共用 NPU 算力。
- 只相容 64 位元程式（§11）。

### 7.1 外來的視窗程式（2026-12-26 使用者決定）

**視窗服務是我們自己的 `z-win`**（階段三設計 §6.3），X Window、Windows、Mac 的視窗程式都要能在上面跑。

**範圍：只要能執行視窗程式〔定〕**（2026-12-26 使用者決定），不是重做一個 Windows 或 macOS：

- 要做的：一般的應用程式，它們要的函式庫、檔案、網路、視窗。
- **不做**：Windows、macOS、Linux 的驅動和核心模組；他們的桌面、工作列、登入、系統服務。要靠驅動才能用的程式（某些防拷、遊戲反作弊、硬體工具）就不支援。
- 所以不走 ReactOS 的路：它連 Windows 的驅動都要能跑，核心得做得和 Windows 一樣。它的程式也不拿來用，授權是 GPL，而且是照 NT 核心寫的。

**`z-win` 只提供最基本的幾件事，不懂任何一家的規定**：

- 一塊共用記憶體當畫面，和「哪裡變了」。Zeton 自己的程式說「有哪些東西」就好；外來程式自己畫好整塊畫面交過來，兩種都要收。
- 滑鼠、鍵盤、多國語言的輸入法（階段三設計 §6.3）；視窗標題、大小、放到最大；選單這種跳出來的小視窗；游標；複製貼上。

**中間用一座橋 `z-waylandd`〔建議，階段四開工前再定〕**：Wayland 是現在 Linux 桌面用的介面，做的事和上面那幾項很像。做好這一座，現成的專案就能接上來，不用替三家各寫一套：

| 程式 | 怎麼接 | 2026-12-26 查到的狀況 |
|---|---|---|
| 新的 Linux 程式 | 直接用 Wayland | — |
| X Window 程式 | Xwayland：完整的 X 伺服器，自己又是一支 Wayland 程式 | Wayland 官方文件就建議這樣做，不要自己寫 X 的支援 |
| Windows 程式 | Wine，用它的 Wayland 驅動 | Wine 10 起預設包含，還在補到和 X11 一樣完整；也可以先走 Xwayland |
| Mac 程式 | Darling | 官方說不少 Carbon、AppKit 程式已經能跑，但還很粗糙；大型的還不行 |

- **順序**：Linux 相容層 → `z-waylandd` → Xwayland → Wine → Darling。後面三個本來都是 Linux 程式，所以 **Linux 相容層做好是前提**。
- 原本寫的「精簡版 Wine 自己做」因此建議改成直接用 Wine；`z-wine` 只負責把它開起來、給權限。Mac 也一樣。
- **安全**：X 的程式可以互看畫面和按鍵，所以每個沙盒各開一份 Xwayland，不共用。外來視窗的標題列由系統畫，標明是哪一種程式；蓋不住「要你同意」。複製貼上要使用者真的按了才給。
- **需要自由移動、重疊的視窗**，所以 `z-win` 的第二版要在這之前完成；跳出來的小視窗第一版就要留好位置。
- **限制**：沒有顯示卡驅動時，3D 全靠 CPU，遊戲、剪輯軟體不能期待（§7.2）。x86 的程式只能在 x86 的機器上直接跑，ARM、RISC-V 要另外轉譯。不會是「每支都能跑」，要一支一支試。
- **授權**：Wine 是 LGPL、Darling 是 GPLv3，當成分開的程式附上，照規定提供原始碼；不和我們的程式連結在一起。Windows、macOS 的檔案一個都不放。

**開工時可以參考 PocketNT**（2026-12-27 使用者決定記下來；<https://github.com/everettjf/PocketNT>，在 Android 手機上直接跑 Windows ARM64 程式，0.1.0）。它是 GPL-3.0，**只看做法，不抄程式**。階段四照舊用 Wine，這裡不變。

| 看什麼 | 用在哪裡 |
|---|---|
| 程式呼叫系統時在外面攔下來，由一支普通程式回答；核心不用懂那個系統 | Linux 相容層，和微核心的方向一樣 |
| 系統呼叫的編號不寫死，啟動時從 DLL 讀 | 只有直接載入微軟的 DLL 才需要；用 Wine 時不用，當備案 |
| ARM64 的機器直接跑 ARM64 版的 Windows 程式，不用轉譯 | ARM 平板（§8.5） |

不學的：它要用微軟的 DLL，使用者要有 Windows 授權；Windows 的權限有保留但沒有真的擋，我們由權能來擋。

### 7.2 3D（2026-12-26 使用者決定）

先做不需要 3D 的介面（像 OpenStep，階段三設計 §6.3），有顯示卡驅動以後再增加視窗的 3D 能力。

- **統一用 Vulkan**，其他的都轉成它，顯示卡那邊只要做好一種：OpenGL 用 Zink，Windows 的 DirectX 8–11 用 DXVK、12 用 vkd3d-proton。Mac 的 Metal 沒看到成熟的做法，先不做。
- 用現成的 Mesa，它在程式自己的位址空間裡跑；顯示卡驅動是另一支服務 `z-gpud`，只負責排隊、分記憶體、把不同程式隔開。

| 步 | 做什麼 | 什麼時候 |
|---|---|---|
| G1 | 用 CPU 算 3D（Mesa 的 Lavapipe）；很慢，拿來測試和跑簡單的 | 階段四，Linux 相容層之後 |
| G2 | 虛擬機的顯示卡 virtio-gpu；我們的 vm-native 已經跑得動 Vulkan | 階段四，和 Wine 一起 |
| G3 | 視窗的 3D 能力：`z-win` 用顯示卡疊視窗、加效果，程式在視窗裡畫 3D | G2 之後 |
| G4 | 真的顯示卡，先做 Intel 內顯（第 12 代，Acer 那台）；參考 Genode 的做法 | 階段五，IOMMU 之後 |

- **現在只要留位置**：`z-win` 收得了「放在顯示卡裡的畫面」；`z-gfx` 的圖已經有 `probing`、`native`，不用改。
- **驅動當掉**：`z-gfx` 退回基本畫面，視窗和程式還在；正在畫 3D 的程式會收到「裝置不見了」，由它自己重來。
- **安全**：顯示卡會自己讀寫記憶體，所以 G4 要等 IOMMU。每支程式在顯示卡裡也要有自己的位址空間。
- **要注意**：Lavapipe 會在執行時產生程式碼。我們不准同一頁可寫又可執行，要先寫好、再改成只能執行。
- **做不到的**：MacBook Air 2014 的內顯太舊（Genode 從第 8 代才支援），多半只能用 CPU；NVIDIA 要廠商的韌體，不做。Linux 的 Intel 驅動約 10 萬行，G4 是很大的工作。

### 7.3 外來的程式：一張圖、一個 state，以後可以搬到另一台電腦〔方向定〕（2026-12-27 使用者決定）

**每支 Linux、Windows 程式配一張很小的圖，裡面只有一個 state `main`**，收到 event 就反應。我們看不到程式裡面的流程，畫再多格也是猜的。Mac 程式也一樣。

```xml
<!-- 示意，階段四開工前才定案 -->
<state id="main"> <!-- 程式在跑；它自己的流程我們看不到 -->
  <transition event="window.close"/> <!-- 按了關閉：換成那個系統的說法告訴它 -->
  <transition event="app.quit"/> <!-- 要登出了，請它結束 -->
  <transition event="network.changed"/> <!-- 換了網路 -->
  <transition event="disk.removed"/> <!-- 它開著的隨身碟被拔掉 -->
  <transition event="move.freeze"/> <!-- 要搬了：把執行緒全部停住，收好狀態 -->
  <transition event="move.resume"/> <!-- 繼續跑 -->
</state>
```

- **開、當掉、收掉不畫在這裡**：已經由 `z-appd` 的 `z-app` 管，每支程式一份。所以這張只要一個 state 就夠。
- **系統呼叫不變成 event**。一支程式一秒可能呼叫幾萬次，走圖會慢很多（一秒超過一千次的不進圖，服務流程圖 §2、§6）。讀寫檔案、網路、畫圖直接處理；進圖的只有偶爾才發生的事。
- 當掉時要看的是 coredump 和最近 256 次系統呼叫（階段三 §5），不是這張圖。
- 一支程式又開出子程式：整組算一份，一起停、一起搬。Wine 的程式連同它自己的背景服務也是一組。

**搬到另一台電腦繼續執行**

做得到，因為程式和系統之間的東西（開著的檔案、計時器、行程編號）都在我們的相容層手上，不在核心裡。Linux 上的 CRIU 也是同樣的想法：停住、存下來、在別的地方接著跑。

步驟和服務的交接換版（階段二 §4.4）很像，會是另外一張圖，`main` 不用改：

1. 先看對方能不能接：CPU、相容層的版本、記憶體、檔案。不行就說原因，程式照跑。可以的話，你按同意才開始送。
2. 一邊跑一邊先送記憶體，最後才停住，送剩下的，停的時間才短。
3. 對方接好、說「在跑了」，這邊才收掉。**同一支不能兩邊同時跑**；接不起來就在這邊繼續。
4. 剛好斷線、不知道對方跑了沒：兩邊都先停著，問人，不自己猜。

| 東西 | 搬不搬得過去 |
|---|---|
| 記憶體、執行緒、計時器 | 可以 |
| 開著的檔案 | 可以；檔案要一起送，或兩台都看得到同一份 |
| 視窗 | 可以；在新的那台重新接上 `z-win`，請它重畫 |
| 網路連線 | 多半會斷，由程式自己重連 |
| 顯示卡裡的東西、USB 裝置 | 不行；正在用的先不能搬 |
| 綁機器的授權 | 可能要重新啟用，這個我們不處理 |

- **兩台要同一種 CPU**：x86 搬到 x86。指令集不夠的那台不能接；跨到 ARM 要靠轉譯，不列入。
- **安全**：記憶體裡有密碼和正在編輯的內容。兩台要先配對過、整段加密、你按同意才搬；權限到新的那台重新給，不跟著帶過去。
- **先做最簡單的**：停住存到磁碟、在**同一台**接著跑。這做得好，搬到別台只是換個地方讀。

| 先後 | 做什麼 | 什麼時候 |
|---|---|---|
| 1 | `main` 這張圖，相容層收得到上面那幾種 event | 階段四，和 Linux 相容層一起 |
| 2 | 存下來，在同一台接著跑 | 相容層穩定以後 |
| 3 | Zeton 自己的程式搬到另一台（有狀態圖，最容易） | 之後 |
| 4 | 單一支 Linux 程式，再來是一整組和 Wine | 之後 |

**相容層一開始就要留好的**，不然之後要重寫：每支程式的狀態集中放在一處、有版本；用自己的編號，不存核心的位址和權能；每一種狀態都要能「寫出來、讀回去」。

### 7.4 命令列的外來程式先做〔定〕（2026-12-27 使用者決定）

在 z-shell 裡直接跑 Linux、Windows 的命令列程式，例如 `top`。它們不需要視窗和顯示卡，所以排在視窗程式（§7.1）前面：

| 步 | 做什麼 | 什麼時候 | 做到的樣子 |
|---|---|---|---|
| — | 我們自己的 `top` | 階段二 P6c，不用相容層 | 看得到誰最忙 |
| L0 | **最小的 Linux 程式**：靜態連結、只印一行字就結束 | 階段二後段做完（P14 之後）馬上試；要先有 P10 浮點、P8b 執行中要記憶體 | 同一個執行檔在 Linux 和 Zeton 印出一樣的字；沒做的系統呼叫會列出來，不當掉 |
| L1 | 終端機：移動游標、顏色、按鍵不等 Enter；讀寫檔案 | 階段四 | `ls`、`cat`、文字編輯器 |
| L2 | 開子程式、假的 `/proc`、訊號 | L1 之後 | Linux 的 `top`、`bash` |
| L3 | **Windows 的 console 程式**：Wine，不開視窗 | L2 之後；要再補執行緒、共用記憶體、本機的 socket | `cmd.exe` 下得了命令；一支常見的命令列工具結果和 Windows 一樣 |

- `/proc` 只給它看自己沙盒裡的程式；要看整台的，用我們自己的 `top`。
- 終端機的控制碼是外來的字，只認得固定幾種，其他丟掉；不能用它改標題、貼東西到命令列。
- **只有 64 位元**（§11，2026-12-27 使用者再確認）。32 位元的應用程式沒有打算做；**舊遊戲例外，之後再說**：多半是 32 位元，還有 DOS、Windows 9x 的，整套放在模擬器裡跑比較合適（J.A.R.V.I.S 的模擬器已經做到 DOS 和 Windows 98），不放進相容層。

## 8. 開機

### 8.1 開機鏈

```
UEFI 機器：韌體 → \EFI\BOOT\BOOT<ARCH>.EFI（Zeton loader，loader.scxml 驅動）→ kernel＋模組 → kernel.scxml
           或 韌體 → \EFI\Zeton\bootmgr.efi（選單：Zeton／Windows／Linux）→ 選中的 EFI
BIOS 機器：BIOS → boot0（MBR，自寫）→ boot1f32（ESP 開機磁區，自寫）→ 第三段（現在用 OpenDuet）
           → DUET 建出 UEFI 環境 → \EFI\OC\OpenCore.efi（＝bootmgr.efi）→ 同上
```

- **loader**（✅ 0.2，`os/boot/uefi/README.md`）：
  - 流程由 `loader.scxml` 驅動。事件有 `done`、`error.gop`、`error.kernel.*`、`error.mapkey`、`error.exit`。沒有動作的 state 直接 done；名字以 fail 開頭的 final 代表失敗。
  - 圖形開機畫面：無極外圈生太極、「無極」字樣、流程列（每個 state 一個節點，失敗變紅）、日誌。有 GOP 時，日誌改寫到序列埠。
  - 三架構：
    - BOOTX64.EFI
    - BOOTAA64.EFI：D-cache 寫回、關 MMU／cache 後交接，`x0 = BootInfo*`
    - BOOTRISCV64.EFI：S-mode、`satp = 0`，`a0 = BootInfo*`
  - BootInfo 和模組用 `EfiLoaderData`，哪幾段是開機檔由 loader 自己記，交接時標成 `BootModules`（2026-12-25，`e3ecda1`）。原本用自訂種類 0x80000057：標準准用，但 Acer 的韌體拿它當陣列索引，叫 `ExitBootServices` 就當掉。
- **開機管理程式 `\EFI\Zeton\bootmgr.efi`**（✅）：
  - 由 `bootmgr.scxml` 驅動：banner → graphics → scan → menu → start。
  - 掃所有分割區，列出 Zeton、Windows、Linux。
  - 選單：方向鍵、1–9、Enter；沒人按鍵 3 秒後自動開。
  - 用 LoadImage＋StartImage 啟動；開失敗的項目標 [failed]，回選單。
- **BIOS 機器**：
  - Zeton DUET 第一、二段（`os/boot/duet` 的 boot0、boot1f32）✅，在 PC 平台測過。
  - 第三段⬜：16 位元前段（檢查長模式、E820、A20、進長模式）＋64 位元韌體核心，之後再以 SCXML 驅動（計畫 C）。現在先用 OpenDuet。
  - 硬碟映像：`mkdisk-duet`。
- **開機階段觀察器**（✅）：
  - 用 SCXML 狀態圖加 `<zeton:probe pc|serial|screen>` 探針，觀察 BIOS → boot0 → boot1f32 → 第三段開到哪一段。
  - 狀態圖：`os/boot/duet/zeton-duet.scxml`、`openduet.scxml`。
  - 命令列：`emulator/tools/observe-boot.mjs <img> <scxml>`。
- 開機流程對照白板（Zeton、Linux、Windows、macOS、傳統 BIOS、DUET）：https://claude.ai/artifact/3JxsY33cY6ciWguRpGFfyh

### 8.2 開機時序（設計目標，邊緣 SoC 約 50 ms 內第一幀推論）

| 階段 | 誰在跑 | 做什麼 |
|---|---|---|
| T1 載入 | 韌體＋loader | 一次把 kernel 和所有基礎服務（打包成開機模組）載入記憶體，不必邊開機邊讀檔案系統（✅：loader 已經這樣載入模組） |
| T2 核心 | Zeton 微核心 | 關中斷、建頁表、開 MMU；初始化中斷、計時器、權能；把 BootInfo 交出去後轉為被動 |
| T3 總管 | z-init | 接管記憶體、建各服務的位址空間 |
| T4-A | z-debugd → z-tensor-pool | **除錯網最先就位**：後面任何服務初始化時當掉都接得住 |
| T4-B | z-actd → z-hald | 安全致動先進入鎖定待命，再初始化感測器 |
| T4-C | z-npud → z-assistd、相容層；z-netd（低優先權） | AI 與外部通訊最後 |

### 8.3 開機時的兩種畫面（2026-12-24 使用者決定）

- **正常模式**（⬜ 以後再做）：只有畫面或動畫，不顯示文字訊息。
- **訊息模式**（✅，現在就是這種）：上方中間是無極圖示，下面是日誌；給開發和查問題用。圖示和 loader 開機畫面是同一份程式（`boot/uefi/icon.h`）。
- **新的 logo〔定〕**（2026-12-26 使用者決定）：黑白相接的 8 字環，下面是「ZETON OS」和紅色印章「無極」，取代現在的太極圖。兩種畫面都用。素材和預覽在 `docs/logo/`。
  - 正常模式播使用者做的動畫（`docs/logo/boot.mp4`，12 秒：大霹靂 → 混沌成環 → 無限 → 陰陽 → 立起來變成 8 字），最後停在 logo、字和一個轉圈的圓，沒有別的。做法見下面。
  - 訊息模式把上面換成新 logo，日誌照舊。
  - **流程列改成彗星**（同一天使用者決定）：彗星頭是現在做到的那個 state，尾巴是走過的路；還沒到的是暗的小星點。換 state 就往前飛。**開機失敗時整顆變紅**，停在出錯的那一步。
  - 彗星不能讓開機變慢：不為了動畫多等。
  - 底色改成接近黑的 `0x0B0B0C`，不用現在的藍色漸層，不然環的黑色那一半看不出來。彗星也是黑白灰；**紅色只給印章和失敗用**。
  - 原圖印章裡的字糊掉了，不是正確的「無極」，改用真的字重做（Noto Serif CJK TC Bold）；「ZETON OS」用 Montserrat。兩種字型都是 SIL OFL，可以用。
- **正常模式的動畫怎麼播**（2026-12-26 使用者給了動畫；做法是建議，做的時候再定）：
  1. **loader 只畫中間一顆星**，也就是動畫的第一點光。每做完一個 state 就亮一點，這時沒有計時器，播不了動畫。
  2. 核心不動畫面，那顆星一直在。
  3. **`z-gfx` 起來後接著播**：星星炸開，就是大霹靂。別的服務同時在背後啟動。
  4. **不讓開機變慢**：系統先好了，就淡出到最後的 logo（半秒內），不等播完；按任何鍵也跳過。系統還沒好就停在 logo，圓一直轉。
  - 動畫不放 mp4，也不放影片解碼器：建置時把前 9 秒轉成一格一張的灰階 JPEG（960×540、每秒 15 格約 3.4 MB；640×360、每秒 12 格約 1.7 MB），z-gfx 只要一個小的 JPEG 解碼。「ZETON OS」、印章和轉圈的圓由程式畫在上面，字才清楚。
  - 動畫有聲音，等有音效驅動再說。原檔的印章字是糊的，已經換掉（`fix_video.py`）。
  - **圖畫好了**（2026-12-26，白板第 52 頁）：`docs/charts/z-splash.scxml`（`class splash`），由 z-gfx 用 `<invoke>` 叫起；`next/` 有要一起換的 `z-gfx`、`z-screen`。z-init 看服務表，用 `screen.booted`、`screen.trouble` 告訴它好了還是出錯。
- **正常模式中途出錯，自動切到訊息模式〔定〕**（2026-12-26 使用者決定）。不然畫面只停在 logo，看不出哪裡壞了。
  - 每一種在圖上都看得到，由那時候在畫的那一個自己切：

| 哪裡出錯 | 圖上哪裡 | 誰印訊息 |
|---|---|---|
| loader | `loader.scxml` 走到 `failed` | loader |
| 核心當掉 | `kernel.scxml` 走到 `panic` | 核心 |
| `z-init` 起不來 | `kernel.scxml` 走到 `degraded` | 核心 |
| 有服務被放棄、30 秒還沒好 | `z-screen` 收到 `boot.failed` → `z-splash` 走到 `messages` | `z-gfx` |
| `z-gfx` 當掉、被放棄，或沒有它 | `z-screen` 走到 `own` | `z-init` |

  - 不會切的：服務當掉但重啟後正常。只記在日誌，動畫照播。`z-gfx` 自己例外：它當掉過就一直用訊息模式，不從頭再播。
  - 切過去以後**不自己切回來**，讓人看得完；前面的日誌也要看得到，所以正常模式照樣記日誌，只是不顯示。
- 還沒決定：平常怎麼選要用哪一種，開機時按哪個鍵可以自己切到訊息模式。

### 8.4 早期主控台

- 在 MMU、中斷還沒建起來以前，各架構都用「輪詢式 early UART」直接寫暫存器印訊息：x86 用 16550，ARM64 用 PL011，RISC-V 用 16550。
- 核心已經有序列埠日誌（✅）。

### 8.5 ARM 平板〔方向定〕（2026-12-26 使用者決定）

現在的平板大多是 ARM，所以 **ARM 平板是正式的目標**，ARM64 不只是在模擬器裡對答案用的。

**但要等 x86 都做完才開始**（2026-12-26 使用者決定，§12.2「平台順序」）。下面先記著，現在不做、也不用買機器。

**已經有的**：核心、服務、IPC、換版都有 ARM64 版，到 P5-1 為止 QEMU 和模擬器都測過。**還沒有的**：從來沒有在 ARM 實機上跑過，cache 維護和記憶體排序模擬器測不出來（階段一 §12）。

| 平板 | 怎麼開機 | 做不做 |
|---|---|---|
| 開放的 ARM 平板（例如 PineTab2，RK3566） | 開機程式是開源的 U-Boot，本身可以當 UEFI 用，現在的 `BOOTAA64.EFI` 理論上可以直接用 | **第一個目標** |
| Snapdragon 的 Windows 平板 | UEFI，但裝置只寫在 ACPI 的 AML 裡（階段二 §8.2），我們不讀 | 先不做 |
| 可以解鎖的 Android 平板 | 沒有 UEFI，照 Android 的格式載入 | T5：另外寫一小段開機程式，把 DTB 轉成 BootInfo；核心不用改 |
| 使用者手邊的舊 iPad | 只認 Apple 的簽章；部分舊機型有人靠開機程式的漏洞跑起 Linux | T6：平台移植都做完才試（2026-12-26 使用者決定）；型號還沒確認 |
| 其他 iPad、不能解鎖的平板 | 只認原廠簽章 | 不裝，用瀏覽器連回 Zeton |

| 步 | 做什麼 | 什麼時候 | 做到的樣子 |
|---|---|---|---|
| T1 | **第一台 ARM 實機開機** | x86 做完之後的第一步 | 從記憶卡或隨身碟開機，z-init 檢查全過；同一套測試連跑 100 次，抓 cache 的問題；日誌留得下來 |
| T2 | 認得不在 PCI 上的裝置：USB、記憶卡、內建儲存 | T1 之後 | 接鍵盤能操作，讀寫記憶卡，拔掉再插回來能恢復 |
| T3 | 觸控：I2C 和觸控晶片的驅動，事件送 z-inputd | T2 之後 | 不接鍵盤滑鼠，只用手指就能登入、開程式、打字 |
| T4 | 當平板用：電池、充電、亮度、睡眠、轉向、Wi-Fi | T3 之後，Wi-Fi 另外排 | 拔掉電源能用、蓋上會睡、電快沒了先存檔再關機 |
| T5 | 可以解鎖的 Android 平板，一次做一台 | 最後 | 同一份核心和服務，只多開機程式和那一台的驅動 |
| T6 | 使用者手邊的舊 iPad，當實驗 | T1–T5 之後 | 先看型號能不能做；能的話開得了機、看得到看板就算完成 |
| T7 | 手機：撥接電話、簡訊、行動網路（2026-12-26 使用者決定排在這裡） | 平板都做完之後 | 用說的就能決定接不接、回什麼（階段三 §6.4）；撥得了緊急電話 |

- **每台的差別只放在三個地方**：開機程式、DTB、驅動。核心和其他服務不准為某一台平板加特例。
- **T1 已知要改的**：RK 系列的序列埠是 16550，但暫存器間隔 4 byte，loader 和核心現在只支援 1 byte（階段一 §4.2）。
- **買機器以前先確認**：可拆鍵盤接在哪一種 USB 上。我們只做 xHCI（階段二 §9.5），接在 EHCI 上的話鍵盤不能用，要另外接。
- **先用開發板也可以**：RK3588 的板子有現成的 UEFI 韌體，也有 NPU，之後可以給 `z-npud` 用。但沒有觸控和電池，只能做 T1、T2。
- **寫驅動**：觸控、電池、充電每台都不同，正好用階段三的「AI 寫驅動」（狀態圖＋動作清單，管理者同意才掛載）。充電和電壓設錯會弄壞機器，**這一類不交給 AI 自己試**，只能照廠商的數值，由人看過。
- **外來的程式**：ARM 平板上直接跑的是 ARM 版的 Linux、Windows 程式；x86 的要另外轉譯，會慢（§7）。
- **手機比平板難**：通話靠數據機，韌體和協定多半不公開，電信業者也可能只准認證過的機型用 4G、5G 通話。選機型時先查這一項；緊急電話沒做好以前，不能當平常用的手機。
- 觸控的畫面怎麼排，見階段三設計 §6.3。

## 9. 除錯

| 層級 | 對象 | 機制 |
|---|---|---|
| 硬體／模擬器 | 核心早期（還沒進使用者空間） | 模擬器中斷點與單步（✅ Zeton 模擬器、vm-native）、QEMU `-s -S`＋GDB；實機用 JTAG／SWD；early UART |
| 核心 | 例外、狀態 | 例外時印 ESR／ELR／FAR 等，statemap 把 PC 對回「模組.state」（✅）；SCXML trace 裝置（✅） |
| 使用者空間服務 | 驅動、AI、相容層 | **z-debugd**（🔶：日誌、飛行紀錄、面板已做；GDB、停點是 P2） |
| 整機 | VM 層 | 除錯中心 `/debug`＋zeton-mcp（AI 也能操控）（✅，§14） |

**z-debugd 設計**：
1. 服務觸發例外時，核心凍結那條執行緒，經 Fault Endpoint 把例外 IPC 送給 **z-init**；z-init 留著不回覆，再通知 z-debugd 來抄現場。這樣 z-debugd 死了，故障還是有人接（階段二設計 §5.2）。
2. z-debugd 講 **GDB Remote Serial Protocol**（RSP），開發機直接用 `gdb`／`lldb` 經 UART 或網路連上（網路的做法見階段二設計 §5.6）。
3. 核心只提供 4 類原語（受權能保護），不解析 ELF、不懂 GDB 協定：
   - 凍結／恢復執行緒
   - 讀寫暫存器（含單步旗標）
   - 唯讀映射目標的記憶體頁（零拷貝檢視）
   - 讀 PMU 效能計數器（延後，階段二還沒有人用）
4. **飛行紀錄器**：環形緩衝記錄最近約 1,000 筆 IPC 描述符與時間戳，當機後可以「倒帶」看服務之間的通訊順序。也記錄 SCXML 的 state／event 軌跡。
5. **AI 輔助驗屍**（選配）：把暫存器現場、呼叫堆疊、最後幾筆 IPC 和當時的 SCXML 狀態打包，交給診斷模型產生根因摘要，接上 §6 的自我修復。
6. **安全**：出貨版可以不啟動 z-debugd，或用硬體熔絲鎖住寫入權能；安全金鑰區永遠不給。

## 10. 目錄配置

2026-12-23 起 Zeton 是自己的版本庫（`twneolee/Zeton`，從 J.A.R.V.I.S 的 `os/` 獨立出來，歷史保留）。J.A.R.V.I.S 用 git submodule 把它放在 `os/`，所以本文寫的 `os/…` 就是 Zeton 版本庫的根目錄。

```
Zeton/                    （＝ J.A.R.V.I.S/os/）
├─ boot/ kernel/ libs/ include/ services/ ai/ scripts/
├─ tools/       主機端工具：statemap、elf2efi、mkdisk
└─ docs/        設計文件（正本）、diagrams/

J.A.R.V.I.S/
├─ os/          submodule → twneolee/Zeton
├─ emulator/    網頁模擬器；開發文件放 emulator/Doc；ARM64 CPU 的 C 原始碼在 emulator/native/arm64
├─ vm-native/   伺服器端原生 VM（C11）
├─ tools/       scxml-editor
├─ docs/claude/ 各模擬器狀態文件
└─ iso/         測試用光碟映像與 Linux 映像（不進 git）
```

- 規劃中的使用者空間服務放 `os/services/`；相容層放 `os/compat/`（⬜）。
- ERP_VB 的 ASP 檔（GetPostedValue.asp 等）不屬於 J.A.R.V.I.S。

## 11. 只支援 64 位元

- 支援 x86_64、aarch64、riscv64（RV64）。不做 32 位元版（i386／IA32、ARMv7／AArch32、RV32），也不跑 32 位元程式。
- **理由**：
  - **AI 需要大位址空間**：模型權重、KV cache、影像緩衝放不進 32 位元的 4 GB。
  - **IPC 頻寬**：同樣 8 個暫存器，64 位元一次傳 64 bytes，剛好一條 cache line。
  - **硬體趨勢**：新 ARM 核心（A510／A710 起）在硬體上已經拿掉 32 位元模式；Apple Silicon 不支援；邊緣 NPU SoC 幾乎都是 64 位元。
  - **核心更小更安全**：沒有 compat 系統呼叫轉換層（那是歷史上常出漏洞的地方），也沒有 2038 年問題。
- **影響**：
  - UEFI 只出 BOOTX64.EFI、BOOTAA64.EFI、BOOTRISCV64.EFI。32 位元 UEFI 韌體（BOOTIA32.EFI，例如早期 Intel Mac、部分 Atom 平板）不支援。
  - kernel 是 ELF64；BootInfo、記憶體地圖、IPC 都不用考慮 32 位元相容。
  - BIOS 機器的 boot0、boot1f32 一定是 16 位元（BIOS 的規定），只是過渡。DUET 第三段的前段要先用 CPUID 檢查長模式，沒有就在畫面上顯示「需要 64 位元 CPU」後停機。
  - 只有沒有 MMU 的感測協處理器（32 位元 MCU 小核）可能跑別的韌體，那不是 Zeton。
  - 模擬器（emulator、vm-native）照樣能跑 32 位元客體（DOS、Windows 9x、32 位元 Linux），那是模擬器的功能，不是 Zeton 的。

## 12. 進度與路線圖

### 12.1 Zeton 本體

- ✅ UEFI loader：GOP、ACPI RSDP、ELF64、SCXML 模組、記憶體地圖、交接（`BootInfo`）。loader 0.2 的三架構、SCXML 驅動、圖形開機畫面見 §8。
- ✅ 開機管理程式、開機階段觀察器、Zeton DUET 第一、二段（§8）。
- ✅ kernel：序列埠日誌、開機畫面、IPC 端點表、模組登記。
- ✅ state ↔ section 對映、zeton-statemap、位址查詢。
- ✅ libs/scxml freestanding 直譯器（與模擬器 JS 版逐行一致）：kernel.scxml 驅動開機，6 個模組含跨模組 `<send>`。
- ✅ SCXML trace 裝置、熱重載 `module::reload()`、主機命令信箱。
- ✅ 規則式 AI supervisor（原本在核心，P3-4 起是 z-taiji、z-yang、z-yin 三支服務）。
- ✅ riscv64、x86_64、aarch64 都能在模擬器開機（aarch64：PL011 主控台，例外向量印 ESR/ELR/FAR）。
- 🔶 驗證範圍：
  - 已測：主機端假 UEFI（三架構設定、44 個情境，含開機管理程式 13 個）；模擬器 ARM64／RISC-V 真 CPU 跑 EFI 檔到 kernel idle。
  - **真的 QEMU 8.2.2＋EDK2**（2026-12-22，雲端）：x86_64（q35）、aarch64（virt、cortex-a72）、riscv64（virt）都從 UEFI loader 開到 kernel idle。
  - kernel 的載入位址被韌體佔用時會搬到別的地方（階段一 S1）。
  - **第一台實機通過**（2026-12-24）：MacBook Air 2014 從 USB 開機，z-init 的檢查全過。工具：USB 映像 `os/scripts/mkusb.sh`，日誌顯示在螢幕上並寫回隨身碟，步驟見 `os/docs/實機測試.md`。
- ✅ 階段一 S0（2026-12-23）：BootInfo v2（硬體資訊由 loader 解析 ACPI／DTB）、RISC-V 從 S-mode 開機、位址改 64 位元精確、QEMU 自動測試（8 種情境）。
- ✅ 階段一 S1（2026-12-23）：kernel 執行在高位址 `0xFFFF_FFFF_8020_0000`、用自己的頁表。程式碼不可寫、資料不可執行、空指標和堆疊爆掉都會故障，並印出是哪個 state。QEMU 32 種情境、網頁版與原生模擬器三架構都通過。
- 🔶 分頁、higher-half ✅；開機期頁框配置器 ✅（之後由 Untyped 取代）；位址空間編號 ✅（x86 的 PCID、ARM64 和 RISC-V 的 ASID；硬體沒有就照舊清 TLB，階段一設計 §5.3）。
- 🔶 例外入口（GDT/IDT、向量表）、中斷、計時器 ✅；Deadline 排程器 ⬜。
- ✅ 階段一 S2（2026-12-23）：中斷控制器（APIC、GICv2／v3、PLIC）和計時器接好，idle 時 CPU 真的睡。模組的動作故障時只丟掉那次動作、指出 `模組.state`，由 AI supervisor 重新載入那個模組，其他照常；超過 3 次就放棄。QEMU 51 種情境、網頁版與原生模擬器三架構都通過。
- ✅ 階段一 S3（2026-12-23）：權能（Untyped、CNode、Retype、Copy／Mint／Move／Delete／Revoke）。開機後剩下的 RAM 全部變成 Untyped 權能。主機端隨機測試一百萬步，每步和模型比對；三架構在 QEMU 與模擬器的真 RAM 上也走過一遍。使用者程式從 S4 起可以呼叫。
- ✅ 階段一 S4（2026-12-23）：第一支使用者程式 z-init 跑起來了。執行緒、64 級優先權＋10 ms 時間片、各自的位址空間、系統呼叫。z-init 自己做 18 項檢查：碰不到核心、特權指令被擋、忙碌的執行緒輪流跑、撤銷後記憶體能重用。沒有 z-init 或 z-init 當掉時進 `degraded`，其他照常。
- ✅ 階段一 S5（2026-12-23）：程式之間的同步 IPC。訊息可以帶一個權能，回覆可以留著晚點再回，對方消失時不會永遠等下去。單程（同一個位址空間）166／172／198 條指令（x86_64／aarch64／riscv64），目標是 200 以內；跨位址空間 207／220／237 條，還沒到。快慢兩條路徑用同一串隨機操作對過答案。z-init 的檢查增加到 27 項。
- ✅ 階段一 S6（2026-12-23）：訊號（Notification）、執行緒計時器、故障訊息、裝置中斷交給使用者空間。程式故障時，負責的程式會收到「在哪裡、為什麼」，可以修好再讓它從原地繼續；主控台按鍵已經由 z-init 用中斷接收。快速路徑只多 1 條指令。z-init 的檢查增加到 34 項。
- ✅ 階段一 S7（2026-12-23）：服務框架。每支服務是獨立的程式、自己的位址空間、自己的狀態圖；當掉時報出在哪個 state，由 z-init 重啟，30 秒內第 4 次就放棄。直譯器只有一份、唯讀共用。`<invoke>` 能在進入 state 時啟動服務、離開時收掉。螢幕上有服務看板。
- ✅ 階段一 S8（2026-12-23）：主、備兩隻 z-init。主的故障或卡住，備的接手，其他服務不重啟。在隨機的位置弄死主的 300 次，三架構都撐得住。z-init 自己也由狀態圖驅動：角色一張，每支服務一張。檢查增加到 53 項。
- ✅ 階段一 S9（2026-12-23）：換位址空間時不必再清 TLB（PCID／ASID）。執行緒的狀態寫成 `kernel/thread.scxml`，測試時和核心逐步對答案。「做完的樣子」逐句有自動測試（階段一設計 §12.2）。第一台實機也通過了（2026-12-24）。
- ✅ 階段二 P0（2026-12-24）：服務之間直接互送事件，不經過 z-init；其中一支死掉再回來，另一支會收到 `peer.down`、`peer.up`，通道照用。寫壞通道或假冒通知都傷不到對方。檢查增加到 58 項。
- ✅ 階段二 P1（2026-12-24）：z-debugd 接管序列埠和核心日誌；每支服務都有飛行紀錄，模擬器的面板看得到使用者空間服務目前在哪個 state。z-debugd 死掉或卡住時，核心接著印日誌、z-init 重啟它，其他服務不受影響。檢查增加到 61 項；QEMU 81 種完整跑一輪全過（2026-12-25，`7bdae59`）。
- ✅ 第一次進入使用者空間；z-init（Root Task）監督服務、有備援。
- 🔶 Capability 權能樹 ✅；Fastpath IPC（1+7 暫存器）✅；Notification ✅。
- ✅ 階段二 P2（2026-12-25，`117069b`）：用真的 gdb 停在某一行、單步、讀寫變數；面板的停點只停那支服務。z-init 檢查 67 項，QEMU 90 種完整一輪全過。
- ✅ 階段二 P3（2026-12-25，`bb2df01`）：**核心裡只剩 `kernel.scxml`**，原有的模組都搬到使用者空間。畫面由 z-gfx 畫，它當掉時 z-init 接著畫；螢幕上列出每支服務的 state 和中文說明；AI 三支只提案，先試用 30 秒、不行就退回，試用中 z-init 換人也接著做完。`bdm` 只有開發版、只在開機時有；出貨版建得出來，裡面沒有除錯用的東西。z-init 檢查 84 項；QEMU 開發版 78 種、出貨版 75 種全過；**MacBook Air 2014 實機 84 項全過**。
- ✅ 階段二 P3b（2026-12-25，`45e994c`）：event 帶的資料先寫定義、再產生程式；加欄位不用全部重新 build；面板看得到內容。
- ✅ 階段二 P3c（2026-12-26，`0cb097b`）：定義檔換成 proto3 的 `.proto`，event 的前綴是送出它的那張圖的 class，傳送的格式不變；服務編號從 1 算起。
- ✅ 階段二 P4（2026-12-26，`fbebc54`）：從序列埠下命令（`ps`、`state`、`send`、`kill`、`restart`、`gdb`、`log`、`help`），看得懂中文、打錯會提示；命令由 z-init 檢查身分後才做，做到一半 z-init 換人也會做完。z-init 檢查 87 項；QEMU 開發版 81 種、出貨版 78 種全過。
- ✅ 階段二 P5（2026-12-26，`b3ed5ba`）：找得到裝置（`dev`），從磁碟讀 FAT32（`ls`、`cat`、`find`），不用重開機就能換一支服務，換壞了 30 秒內自動退回；服務上限 16 → 64，放滿也起得來。z-init 檢查 90 項；QEMU 開發版 87 種過 86 種（剩下一種是測試腳本等錯字，改好後單獨重跑過了，沒有整輪重來）、出貨版 84 種全過。**磁碟只在虛擬機測過**：實機沒有 virtio，要到 P13（USB）才讀得到隨身碟。
- ✅ 階段二 P5b（2026-12-26，`0f8ddd2`）：執行中加入、移除服務，不用重開機；先列出它要的權限，同意才給，會當的 30 秒內自動移除；執行檔的 SHA-256 不對就不啟動。z-init 檢查 98 項；QEMU 從頭跑兩輪都全過（開發版 87、出貨版 84），Bochs 也過。
- ✅ 階段二 P6 完成（P6-1 `06d5715`、P6-2 `631d34b`，2026-12-26）：用鍵盤（virtio、PS/2）在螢幕上下命令，不接序列埠也能操作；看板分頁；`chart` 命令在螢幕上看流程圖，現在的 state 會亮。QEMU 從頭跑一輪全過（開發版 88、出貨版 85），Bochs 也過；實機等 P14a。下一步 P6b。
- ⬜ 其他平台：把 x86 做好的補到 ARM64、RISC-V 64，再做 ARM 平板 T1–T5、舊 iPad T6（§8.5）。**x86 都做完才開始**（§12.2）。
- ⬜ 多核：Zeton 自己叫醒其他核（ARM 用 PSCI CPU_ON；模擬器兩版都已支援 1–4 顆）。
- ⬜ 真正的 AI 模型 supervisor。
- ⬜ 每個 state 頁對齊與頁保護、state 層級熱替換。
- ⬜ Zeton DUET 第三段（計畫 C）。

### 12.2 路線圖（合併 ZeroN 推演的四個階段，加上出貨準備）

**平台順序〔定〕**（2026-12-26 使用者決定）：**先把 x86_64 都做完，再做其他平台**。從 P5 起適用，取代原本的「每一步三個架構都過才進下一步」。各份文件的完成標準寫「三架構」的，現在都只要 x86_64 過就算完成。

- **ARM64、RISC-V 64 已經做好的留著**：不刪，照樣要編得過，原有的測試照跑。壞了，順手修得好就修；要花時間的記下來，不擋住 x86 的進度。
- **新功能先不移植**：驅動、換版、多核、浮點、KPTI 這些，其他平台可以回「不支援」。
- **不把路堵死**：架構差異照舊只放在 `arch/`（§4.6），共用的程式不要直接寫 x86 的指令或假設。這幾乎不花時間，之後才補得回來。
- **代價**：之後補的時候要一次面對很多步，ARM 才有的問題（cache、記憶體排序）也會晚點發現。
- 模擬器（J.A.R.V.I.S）的 ARM、RISC-V 是另外的專案，不受這條影響。

1. **微核心原型**：頁表與位址空間、例外與中斷、權能樹、Fastpath IPC、第一次進入使用者空間（z-init）。每一步先做 x86_64，再 ARM64、RISC-V 64，三個都過才進下一步。含服務自帶 SCXML、當機報出 state、螢幕看板、主／備 z-init。**詳細設計與步驟（S0–S9）見階段一設計文件。**
2. **服務骨架與除錯網**：z-init → z-debugd（GDB RSP、飛行紀錄器、接上 statemap 與 SCXML）→ z-shell → virtio 磁碟／網路／輸入 → z-tensor-pool（零拷貝佇列）；現有模組搬出核心（`kernel.scxml` 留著跑開機），之後做開發版的 A/B 保底和核心熱更新（步驟 H0–H8 見 `Zeton-系統熱更新設計.md`）。AI 層要用的基礎也在這一階段（2026-12-23 定案）：多核、浮點／SIMD、TCP／TLS、可寫的資料分區、USB。多人使用的登入和從網路進來也在這一階段（P15、P16）。**分兩段做**（2026-12-25 使用者決定）：前段 P0–P6、P6b、P6c（`top`）、P12、P12b（關機、重開機）、P13，在實機上用鍵盤、螢幕、隨身碟操作，先驗收（P14a）；後段是網路、多核、浮點、執行中要記憶體、換版不中斷、管理者登入和從手機連回來、KPTI（P7–P11、P8b、P15、P15b、P16、P16b、P14）。**詳細設計與步驟見階段二設計文件 §13。**
3. **AI 層**：z-npud、z-assistd、Neural Translator 命名空間；太極／陽／陰換成真正的模型；自我修復閉環。網頁版 x86 的 virtio 也在這一階段。**先留著討論，進這一階段以前再定下怎麼實作**（2026-12-26 使用者決定）；目前的方向和步驟見階段三設計文件。
4. **安全閉環與相容層**：先做命令列的外來程式（L1–L3，§7.4；L0 在階段二做完就試）。z-actd 心跳熔斷、Deadline 排程；Linux shim → Windows 相容 → Mac 相容 → 跨指令集轉譯。Linux、Windows、Mac 的程式都要能跑，包含視窗程式（2026-12-26 使用者決定，§7.1），當掉時 AI 用 coredump 找原因（階段三設計 §5）。每支外來程式一張只有 `main` 的圖，以後可以搬到另一台電腦接著跑（§7.3）。
5. **多人使用、出貨準備**（最後才做）：先做多人同時使用（M1–M3，2026-12-26 使用者決定移到這裡，`Zeton-多人使用設計.md` §10）；再來是出貨版把更新存進隨身碟、更新包簽章（熱更新 H8）；公開發佈前的安全項目（KASLR、評估 IOMMU；KPTI 提前到階段二 P15b）。 真的顯示卡的 3D（Intel 內顯，§7.2 的 G4）也在這裡，IOMMU 之後。

## 13. 待定與差異

| 項目 | ZeroN 推演 | Zeton 現況／決定 |
|---|---|---|
| 名稱 | ZeroN（撞名） | **Zeton（無極）**，定案 |
| 語言 | Rust（no_std） | **C++20**，定案（2026-12-23 再比較過：核心維持 C++；使用者空間服務各自是獨立 ELF，階段二可以逐支考慮 Rust） |
| 平台 | ARM64＋RISC-V 優先 | 支援三架構不變；**x86_64 先全部做完，再做 ARM64、RISC-V 64**（2026-12-26 使用者決定，取代原本的「完成度保持一致」，§12.2）。ARM 平板是之後的正式目標（§8.5） |
| 模組在哪裡跑 | 全部是使用者空間服務 | 使用者模式已經有了（S4），原有的 5 個模組也搬到使用者空間了（P3-4），核心只留 `kernel.scxml` 跑開機，SCXML 直譯器只由 z-init 帶一份，各服務共用程式碼、各自跑自己的圖（2026-12-23 定案，階段一設計 §10.7） |
| 服務名稱前綴 | `z-`（Zero） | **沿用 `z-`**，定案（2026-12-23，取代同一天稍早的「不加前綴」）：`z-npud`、`z-assistd`、`z-debugd`…，放在 `\Zeton\services\`。init 改成 `z-init`；還在核心裡的 gfx、net、taiji、yang、yin 也現在就改成 `z-gfx`、`z-netd`、`z-taiji`、`z-yang`、`z-yin`。程式已經改好（2026-12-23，`bdce590`），範圍見`docs/Zeton-交接-程式改名-z前綴.md` |
| x86_64 的 IPC 暫存器 | 沒討論 | 階段一設計 §8.1 |
| 核心規模 | ~1.5 萬行 | 目標相同 |

## 14. 開發工具與模擬器

### 14.0 建置

| 元件 | 指令 | 產出 |
|---|---|---|
| Zeton x86_64 | `os/scripts/build.ps1 -Arch x86_64`（Mac：`build.sh x86_64`） | `os/build/x86_64/esp`（`EFI/BOOT/BOOTX64.EFI` + `Zeton/`）＋ `image/`（模擬器） |
| Zeton aarch64 | `build.ps1 -Arch aarch64` | `esp`（`BOOTAA64.EFI`）＋ `image/`（模擬器 ARM64 virt） |
| Zeton riscv64 | `build.ps1 -Arch riscv64` | `esp`（`BOOTRISCV64.EFI`，ld.lld → `os/tools/elf2efi`）＋ `image/`（kernel.elf、kernel.statemap、z-init.elf、modules/、manifest.json） |
| loader 測試 | `bash os/boot/uefi/test/host/run.sh`（主機端假 UEFI，44 個情境）；`cd emulator; node --test tests/zeton-uefi.test.mjs tests/zeton-bootmgr.test.mjs`（模擬器真 CPU） | 開機畫面 PNG |
| BIOS 機器用的硬碟映像 | `os/scripts/mkdisk-duet.sh`／`.ps1`（自動下載 OpenCore 發行包，用其中的 OpenDuet；`os/tools/mkdisk` 做 GPT＋FAT32 ESP） | `os/build/x86_64/zeton-duet.img`：BIOS → boot0 → boot1f32 → DUET → BDS → `EFI/OC/OpenCore.efi`（＝bootmgr.efi）。映像結構有測試，真的 OpenDuet 還沒試；開機階段可用 `observe-boot.mjs` 觀察 |
| ARM64 wasm 核心 | `emulator/native/arm64/build-wasm.sh`（LLVM clang 含 wasm32） | `emulator/web/js/cpu/arm/a64-wasm.js`（單核）、`a64-wasm-smp.js`（多核：shared memory＋TLS）（產物進 git） |
| RISC-V wasm 核心 | `emulator/native/riscv64/build-wasm.sh`（編的是 `vm-native/src/rv/` 同一份 C） | `emulator/web/js/cpu/riscv/rv64-wasm.js`（產物進 git；忘了重編測試會失敗） |
| QEMU 開機 | `os/scripts/run-qemu.ps1 -Arch x86_64\|aarch64\|riscv64`（Mac：`run-qemu.sh <arch>`） | q35+OVMF／virt+AAVMF／virt+OpenSBI+EDK2，序列埠到主控台（2026-12-22 三架構都在 Linux 的 QEMU 8.2.2 實測過；這兩個腳本本身在 Mac／Windows 還沒試） |
| QEMU 自動測試 | `os/scripts/test-qemu.sh`（可以只給情境名稱） | 三架構開到 idle、硬體資訊正確、位址被占用會搬、故意犯錯會故障、模組故障會自動重載、idle 真的睡、權能、z-init 的自我檢查、服務和主／備 z-init 的壓力測試、從 USB 開機並存日誌（共 81 種）；日誌在 `os/build/qemu-test/` |
| Bochs 自動測試 | `os/scripts/test-bochs.sh`（Linux） | x86_64 在有 PCID 的模擬 CPU 上開機、z-init 的檢查全過；QEMU 的模擬 CPU 沒有 PCID |
| kernel 主機端測試 | `os/kernel/test/host/run.sh [步數]` | 權能的隨機測試（預設一百萬步），位址空間、執行緒、排程的隨機測試（二十五萬步）；另用 ASan／UBSan 各跑一部分 |
| 模擬器 | `cd emulator; npm start`／`npm test` | `http://localhost:8081`，零相依、免建置 |
| vm-native | Mac：`vm-native/build-mac.sh`；Windows：CMake + VS2022 | `vm-native`、`test-core` |
| SCXML Editor | `cmake -S tools/scxml-editor -B tools/scxml-editor/build-mac -DCMAKE_BUILD_TYPE=Release && cmake --build …`（Windows 用 VS2022 開資料夾） | Mac：`Zeton SCXML Editor.app`；Windows：`scxml-editor.exe`；Linux：`scxml-editor`＋測試用 `scxml-editor-headless` |

- CMake 選項：`-DZETON_ARCH=x86_64|aarch64|riscv64`（只接受這三個）。
- 建置主機：Intel Mac（目前主要平台）與 Windows PC，兩台經網路指向同一個 J.A.R.V.I.S 目錄。

### 14.1 網頁模擬器（emulator/，Zeton Emulator）

- 平台：RISC-V 64 virt ✅、PC x86/DOS ✅、PC x86_64（Zeton）✅（已併入完整 PC 平台，方便之後寫硬體驅動）、ARM64 virt ✅。
- **ARM64 virt**：CPU 是 C 寫的 AArch64 直譯器，編成 WebAssembly（`emulator/native/arm64/`）。
  - 支援 EL0＋EL1、MMU、generic timer、FP＋NEON；位址與 QEMU virt 相容。
  - 速度：瀏覽器約 60–70 MIPS，WFI 時不空轉。
  - **CPU 功能**：v8.0 加上 v8.1–v8.5 大部分功能：LSE 原子、CRC32、RDM、PAN／PAN2、UAO、HPD、PAC、LRCPC／LRCPC2、JSCVT、FCMA、DotProd、FlagM／FlagM2、FRINTTS、SB、SSBS、DIT、E0PD、RNDR、SPECRES；密碼學 AES、SHA1、SHA256、PMULL。
  - 還沒有：EL2（VHE）、FP16、SHA512／SHA3、BTI 強制、MTE、SVE。
  - **中斷控制器**：預設 GICv3（沒有 ITS／LPI），可改回 GICv2。
  - **多核 1–4 顆**：
    - 網頁版每顆一個 Web Worker；伺服器版每顆一條主機執行緒。
    - CirrOS 4 顆實測過。
    - 細節：`emulator/Doc/arm64-hardware-architecture.md`。
  - **週邊**：
    - PL011 ×2、PL031、framebuffer、SCXML trace。
    - virtio-mmio：blk、net、input、gpu 2D、rng。
    - PCIe＋UHCI／EHCI／xHCI。
  - 可開 Zeton aarch64 與 Linux（CirrOS 0.6.2／Ubuntu 5.15 kernel → shell）。Linux 映像放 `iso/arm64/`。
  - 長期目標：ARM 版 macOS 需要 Apple 的 vmapple 機器。下一步：速度（解碼快取／JIT）。
- **伺服器路徑**：`/zeton/`（riscv64）、`/zeton-x64/`（x86_64）、`/zeton-arm64/`（aarch64）、`/arm64-linux/`、`/zeton-src/`（模組原始檔）。
- **環境變數**：`ZETON_IMAGE`、`ZETON_X64_IMAGE`、`ZETON_ARM64_IMAGE`、`ZETON_ARM64_LINUX`、`ZETON_HOST`、`ZETON_NET_TOKEN`、`ZETON_DEBUG_TOKEN`。
- **PC 平台**：
  - 保護模式、長模式；JIT 到 WebAssembly；SSE～SSE4.2。
  - 目標客體：DOS extender 遊戲、Windows 3.x/9x、32/64 位元 Linux、Zeton。
  - 64 位元 Linux 的第一目標是 Tiny Core CorePure64，之後是 Linux Mint。
- **SCXML 整合**：執行流程與每個 PC 裝置都有 SCXML 狀態圖；有 SCXML Studio 編輯器和 SCXML 中斷點。
- **執行頁與 DEBUG 頁分開**：DEBUG 頁從伺服器列出 VM、點選除錯，訊息全走 WebSocket（`/debug`），區網其他電腦也能連。
- **AI 控制層**：
  - `zeton-mcp` 把 `/debug` 包成 MCP 工具。
  - 支援快照／還原、每台 VM 的 AI 控制開關、客體內 agent 執行指令。
- **測試用迷你 UEFI**（`emulator/tests/uefi-sim.mjs`）：
  - 在 ARM64／RISC-V 核心上直接跑 Zeton 的 EFI 檔，含 LoadImage／StartImage。
  - 只在測試裡用；模擬器本身還沒有 UEFI 韌體。
- **開機階段觀察器**：`emulator/web/js/debug/stage-observer.js`（§8）。
- 三台模擬器、兩個版本的硬體比較：`emulator/Doc/emulator-comparison.md`。

### 14.2 SCXML Editor 桌面版（tools/scxml-editor）

- **技術**：C++17、無第三方函式庫。
  - 直譯器用 `os/libs/scxml`（和 kernel 同一份）。
  - WebSocket／JSON 用 vm-native 的 `ws.c`、`json.c`、`plat.c`。
- **平台**：macOS（Cocoa＋CoreText）、Windows（Win32＋GDI+）、Linux（X11＋cairo）；Linux 另有無視窗模式，給測試、截圖用。
- **功能**：
  - 拖拉畫圖
  - 開存 `.scxml`（保留原文）
  - 檢查器、XML 直接編輯
  - 驗證（W3C＋kernel 限制）
  - kernel 直譯器模擬
  - 連 `/debug` 除錯中心：白板跟著 VM 的作用中狀態走、SCXML 中斷點、單步、送事件、熱重載
- 排版存在 `emulator/statecharts/layouts/<名稱>.json`，和網頁共用。
- **測試**：`ctest`（core、ui、vm-e2e）。Mac、Windows 版雲端沒有實機測過。
- 說明：`tools/scxml-editor/README.md`。

### 14.3 伺服器端原生 VM（vm-native/）

- **技術**：純 C（C11）、無第三方函式庫。VM 和伺服器之間走 WebSocket，VM 可以放在別台機器。
- **執行方式**：
  - 硬體虛擬化：Windows WHPX、Intel Mac Hypervisor.framework。
  - ARM64（`--arch aarch64`，`--cpus 1–4`）和 RISC-V（`--arch riscv64`）用直譯。
- **平台規劃**：macOS、Windows、Linux 三版，macOS 先完成。
- **里程碑**：
  - ✅ M1 直接載入 Linux
  - ✅ M2 virtio-blk 磁碟 → Mint 文字登入
  - ✅ M3 virtio-net＋內建 NAT
  - ✅ 第二顆可寫磁碟
  - M4 顯示卡 → Cinnamon 桌面（virtio-gpu 3D 已在 Intel Mac 上通，見 `docs/claude/x86-接下來-多CPU與virtio-gpu.md`）
  - M5 BIOS 開機、多 CPU、中斷點單步
  - 之後：KVM
- **狀態文件**：
  - `docs/claude/ARM64-狀態.md`
  - `docs/claude/RISC-V-原生VM-狀態.md`
  - `docs/claude/x86-接下來-多CPU與virtio-gpu.md`
- 新機器實作 `src/machine.h` 的 `machine_ops`；分工與介面見 `emulator/Doc/交接-ARM-RISC-V模擬器.md`。

## 15. 版本控制流程

- J.A.R.V.I.S 在 GitHub：`twneolee/JARVIS`，分支 `main`。每做完一步就 commit，訊息用繁體中文。
- 雲端 Claude 直接 push 到 `main`（2026-12-21 起，取代以前的 `claude-main.bundle`）。Mac 和 Windows 11 用 `git pull` 同步。
- **多個對話一起改 main**：push 前先 `git fetch`、`git rebase origin/main`，保持一直線；不要 force push。
- **Zeton 在自己的版本庫** `twneolee/Zeton`，順序是先 commit、push Zeton，再到 J.A.R.V.I.S 執行 `git add os` 並 commit，把 submodule 指到新的版本。反過來做，別台會抓不到。
  - Mac、Windows 更新 J.A.R.V.I.S：`sh claude-sync.sh`，或 `git pull` 後執行 `git submodule update --init os`。
  - BootInfo、statemap、trace 的格式兩個版本庫都有一份，改了要一起改（對照表見 Zeton 的 `README.md`）。
- **專案文件也進 git**：`claude/Zeton-*.md` 的正本在 Zeton 的 `docs/`；其他 `claude/*.md` 放在 J.A.R.V.I.S 的 `docs/claude/`。改專案文件時，同一步也 commit 進去。
- **Zeton 的文件只由「Zeton 作業系統討論」對話修改**（2026-12-25 使用者決定）。開發對話把進度、差異、量到的數字寫進 `docs/開發回報.md`，由討論對話併進來。規則寫在 Zeton 版本庫的 `CLAUDE.md`。
- 分工：一個對話做 x86（DOS 遊戲、多 CPU、virtio-gpu、KVM），另一個做 ARM、RISC-V（網頁版與原生版），Zeton 本體另外一個。

## 16. 相關專案

- scxml-engine：跨平台 C++／CMake 的 W3C SCXML 直譯器。可以作為 Zeton 模組狀態機的基礎；kernel 目前用 `os/libs/scxml`。
