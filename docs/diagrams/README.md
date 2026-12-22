# 設計推演的流程圖（SCXML）

早期 Google AI 模式設計推演（`../Zeton-設計推演-GoogleAI對話.md`，原檔「無極.html」）裡的 Mermaid 圖，全部轉成 W3C SCXML。
重複的圖（同一張圖在「轉 .md」那段又出現一次、或後來有更新版）只留最新的一份，共 19 張。

每張圖兩個檔：`.mmd` 是原圖（Mermaid 原文，沒改），`.scxml` 是轉出來的狀態圖。

| 檔案 | 內容 | 原圖種類 |
|---|---|---|
| `01-嵌入式Linux開機流程.scxml` | 嵌入式 Linux 開機流程（ARM / RISC-V） | 流程圖 |
| `02-Linux核心程式流程.scxml` | Linux 核心程式流程（宏核心） | 流程圖 |
| `03-L4微核心程式流程.scxml` | L4 微核心程式流程（seL4） | 流程圖 |
| `04-macOS-XNU程式流程.scxml` | macOS（XNU 混合核心）程式流程 | 流程圖 |
| `05-Windows-NT程式流程.scxml` | Windows（NT 混合核心）程式流程 | 流程圖 |
| `06-微核心初始化完整流程.scxml` | 微核心初始化完整流程（開機第四步：4.1–4.5） | 流程圖 |
| `07-架構-L4微核心.scxml` | 核心架構圖：L4 純微核心 | 架構圖 |
| `08-架構-Linux.scxml` | 核心架構圖：Linux 宏核心 | 架構圖 |
| `09-架構-macOS-XNU.scxml` | 核心架構圖：macOS XNU 混合核心 | 架構圖 |
| `10-架構-Windows-NT.scxml` | 核心架構圖：Windows NT 混合核心 | 架構圖 |
| `11-架構-ZeroN第一版.scxml` | ZeroN 架構第一版（7 個服務） | 架構圖 |
| `12-架構-GNU-Hurd.scxml` | GNU Hurd 多伺服器微核心架構 | 架構圖 |
| `13-Neural-Translator流程.scxml` | Neural Translator：AI 命名空間請求流程 | 流程圖 |
| `14-零拷貝推論資料流.scxml` | 端到端零拷貝推論資料流 | 循序圖 |
| `15-z-debugd例外處理.scxml` | z-debugd 例外捕捉與遠端除錯流程 | 循序圖 |
| `16-開機時序瀑布圖.scxml` | 64 位元冷開機時序瀑布圖（T1–T4） | 甘特圖（手動轉） |
| `17-架構-跨平台相容層.scxml` | 跨平台原生執行架構（Personality & Translation Layer） | 架構圖 |
| `18-z-linux-shim系統呼叫轉譯.scxml` | z-linux-shim：Linux 系統呼叫攔截與轉譯 | 循序圖 |
| `19-架構-ZeroN最終版.scxml` | ZeroN 整體分層架構（最終版，8 個服務＋相容層） | 架構圖 |

## 怎麼轉的

轉檔程式是 `mermaid2scxml.py`（只用標準 Python）：`python3 mermaid2scxml.py <圖.mmd> process|arch|seq "標題" > <圖.scxml>`。

- **流程圖**（process）：
  - 節點變成 `<state>`，subgraph 變成複合 state，箭頭變成 `<transition>`。
  - 只有一條出路的事件叫 `next`；有好幾條時叫 `next.<目的地>`。
  - 箭頭上的文字和「虛線」會寫進 transition 的 `<log>`。
  - 沒有人指向、只往外指的節點，例如「硬體中斷」「系統呼叫」，是**事件**，不是狀態。它們變成所在階段上的 transition（`evt.<節點>`），在那個階段的任何子狀態都能觸發，這就是原圖「事件驅動循環」的意思。
  - 原圖兩個階段之間沒畫線的地方，照階段順序接上，XML 裡有註解標出來。
  - 沒有事件循環的流程，最後接到 `<final id="end">`。
- **架構圖**（arch）：
  - 各層同時存在，所以整張圖是 `<parallel>`；subgraph 也是 `<parallel>`，只有一個元件時是 `<state>`；元件是 state。
  - 層與層之間的箭頭是通訊管道，不是狀態轉移，所以變成來源上**不換狀態**的 transition（`msg.<來源>.<目的>`）。雙向箭頭兩邊各一條。
- **循序圖**（seq）：
  - 每則訊息一個 state（`step01`、`step02`…），事件 `next`。
  - Note 併到下一步的日誌。
  - `alt`／`else` 變成先選一條路的複合 state（`branch.1`、`branch.2`…）；`opt` 多一條 `skip`；走完自動接下一步（`done.state.*`）。
- **甘特圖**（開機時序瀑布圖）手動轉：
  - 「after X」的相依用 `<parallel>` 表示：tensor-pool 之後，actd、hald → netd、npud → agentd 三條線同時跑。
  - 預估的毫秒數寫在日誌裡。

每個 state 進入時都會用 `<log>` 印出原圖的文字。所以在 SCXML Editor（`tools/scxml-editor`，F5 模擬）或模擬器的 SCXML Studio 裡一步一步送事件，日誌就是原來的流程。

## 檢查過

- 模擬器的 SCXML 直譯器（`emulator/web/js/scxml/interpreter.js`）：19 張都能解析、啟動，每個 state 都走得到。
- SCXML Editor 的驗證（含「Zeton kernel 的限制」）：19 張都是「沒有問題」。
