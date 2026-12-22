# Zeton 架構摘要

完整設計見同資料夾的 `Zeton-設計摘要.md`；階段一的詳細設計見 `Zeton-階段一-微核心原型設計.md`。

## 開機交接
- loader 與 kernel 只透過 `include/zeton/boot_info.h` 的 `BootInfo` 交接
- x86_64：kernel 以實體位址 0x200000 載入（UEFI identity map），SysV ABI，`rdi = BootInfo*`
- aarch64：kernel 在 0x4020_0000；loader 寫回 D-cache、關 MMU／cache 後跳入，`x0 = BootInfo*`
- riscv64：kernel 在 0x8020_0000（S-mode，下面是 OpenSBI）；`satp = 0`，`a0 = BootInfo*`
- loader 本身的流程是 `boot/scxml/loader.scxml`（見 `boot/uefi/README.md`）
- 開機模組：ESP 上 `\Zeton\modules\*.scxml`，loader 全數載入記憶體並列在 `BootInfo::modules`

## 模組模型
- 每個模組 = SCXML 狀態圖 + IPC 端點（之後加上可執行映像）
- 模組只透過 IPC 溝通；SCXML `<send>` 轉成 `ipc::Message`
- 故障流程：模組回報 → AI supervisor 診斷 → 產生修正 → `module::reload()`

## state ↔ ELF section
- 程式：`.zeton.text.<模組>.<state>`；state 私有資料：`.zeton.data.<模組>.<state>`；模組 datamodel：`.zeton.model.<模組>`
- linker script 不列出這些名稱 → 連結器各自輸出成 section（orphan），保留每個 state 的位址範圍
- `.rodata` 結尾頁對齊，可寫的 model / data 才不會和唯讀資料共用一頁
- `zeton-statemap` 產生 `kernel.statemap`（格式：`include/zeton/statemap.h`），loader 載入為開機檔
- 尚未做：每個 state 頁對齊與頁保護、state 層級熱替換（需 PIC 或固定插槽）

## SCXML 執行與 trace
- 每個 `*.scxml` 開機模組由 `libs/scxml` 的 `Chart` 執行；`kernel.scxml` 驅動開機（進入 state 時呼叫 `ZETON_STATE_ACTION` 綁定的函式，kmain 只送 `done`）
- 跨模組 `<send target="#模組名">` 由 module manager 放進對方的外部佇列，`run_pending()` 處理到穩定
- trace 裝置位址經 BootInfo 記憶體地圖（`MemoryType::TraceDevice`）告知 kernel，協定見 `include/zeton/trace.h`；
  Register 紀錄給出 SCXML 原文在 RAM 的位址，模擬器自己解析出同樣編號的狀態樹

## 熱重載與 AI supervisor
- `module::reload(index, 原文)`：先在新的 `Chart` 上載入，成功才取代（重新登記 trace、從初始狀態開始），失敗保留舊的；
  成功的原文成為「最後一份正常版本」（`restore()` 用）。arena 尚不回收舊的狀態圖
- 主機命令信箱（trace 裝置 +0x08..+0x14）：Reload、Event；kernel 的 idle 迴圈輪詢（還沒有中斷）
- `<send target="#_supervisor">` → `supervisor::on_event` 排入佇列，等所有狀態圖穩定後在 `run_pending` 處理
  （送出者當下還在執行，不能立刻重新載入它）
- supervisor：故障 → `report_fault` → 依 taiji 狀態選值班的 monitor（yang_monitors → yang，yin_monitors → yin）
  → `module.fault`；次數 ≤ 3 → `fix.ready`、`restore()`、`module.reloaded`；超過 → `fix.unknown`
- 之後把「診斷與修復」換成真正的 AI 模型，事件介面不變
