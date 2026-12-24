# Zeton 架構摘要

完整設計見同資料夾的 `Zeton-設計摘要.md`；階段一的詳細設計見 `Zeton-階段一-微核心原型設計.md`。

## 開機交接
- loader 與 kernel 只透過 `include/zeton/boot_info.h` 的 `BootInfo` 交接
- kernel 連結在 `0xFFFF_FFFF_8020_0000`，ELF 進入點是實體位址；下面的載入位址被占用時，loader 改放別的 2 MiB 對齊位址
- x86_64：kernel 載入在實體位址 0x200000（UEFI identity map），SysV ABI，`rdi = BootInfo*`
- aarch64：kernel 在 0x4020_0000；loader 寫回 D-cache、關 MMU／cache 後跳入，`x0 = BootInfo*`
- riscv64：kernel 在 0x8020_0000（S-mode，下面是 OpenSBI）；`satp = 0`，`a0 = BootInfo*`
- loader 本身的流程是 `boot/scxml/loader.scxml`（見 `boot/uefi/README.md`）
- 開機模組：ESP 上 `\Zeton\modules\*.scxml`，loader 全數載入記憶體並列在 `BootInfo::modules`

## 位址空間（`kernel/core/mm.cpp`、`include/zeton/mm.h`）
- entry.S 建暫時頁表（`core/early.cpp`）跳到高位址 → `mm::init` 建正式頁表並切換 → 拿掉低位址的恆等對映
- 直接對映區（全部 RAM，不可執行）、裝置視窗（`mm::map_mmio`）、kernel 映像（.text RX、.rodata R、其餘 RW）
- 程式裡的指標都是虛擬位址；BootInfo、trace Register 紀錄裡的是實體位址，用 `mm::p2v`／`mm::v2p` 換算

## 例外與中斷（`kernel/core/trap.cpp`、`arch/*/irq.cpp`）
- entry.S 把暫存器存成 `arch::Context` → `trap_fault`／`trap_irq`；處理時全程關中斷、用自己的堆疊
- 模組的動作經 `trap::run_guarded` 執行：故障 → 印 `模組.state` → 丟掉動作、凍結狀態圖 → `#_supervisor` 收到 `trap.fault` → 重新載入
- 其他故障（kernel 自己、關著中斷時、NMI／SError）→ 印暫存器後停機
- bdm（`kmain.cpp` 的 `bdm_loop`）沒事就 `hlt`／`wfi`；沒有固定 tick，要醒才 `arch::set_alarm`
- 主控台按任何鍵會印出每個模組目前的 state
- 測試用的犯錯動作在 `core/selftest.cpp`

## 權能（`kernel/core/cap.cpp`、`include/zeton/cap.h`）
- 開機後剩下的 RAM 由 `cap::boot_init` 變成 Untyped，放在 `g_root.root_cnode`（之後給 init）；核心自己只留 64 頁給頁表
- 每個物件都從 Untyped 切出來；衍生關係是一條串列加深度，新的孩子插在父親正後面
- 會改權能的操作一次最多做 64 份工作，做不完回 `Again`，再呼叫一次就會接著做
- 測試：`kernel/test/host/run.sh`（隨機操作和模型比對）、`selftest.cpp` 的 `test_caps`（真的 RAM）

## 使用者空間（`include/zeton/abi.h`、`kernel/core/{thread,aspace,syscall,init}.cpp`）
- 核心是事件式的：進核心時暫存器直接存進目前執行緒的 TCB，回去時從 `g_root.current` 還原，換執行緒不用抄。除了 IPC 快速路徑，離開核心都會走 `sched::leave`
- 核心從不讀寫使用者的記憶體；參數、結果全部走暫存器
- 優先權 1–63，同級 10 ms 輪流；0 級是 `bdm`。使用者程式一直忙碌時，核心裡的 SCXML 模組會等到它睡
- `init::start` 只用一般的權能操作替 init 建東西；InitInfo（唯讀頁）告訴它拿到哪些 Untyped
- 使用者程式：`libs/sys`（系統呼叫包裝、進入點、連結腳本）、`services/init`；只能用整數
- 出錯的執行緒停在 `Faulted`，日誌印 `[fault] thread N: …`；有故障端點的由負責的人處理，核心不印。主、備 z-init 都死了 → `root.lost` → `degraded`

## 服務（`services/init/`、`libs/service/`、`include/zeton/service_abi.h`）
- z-init 照 `services.xml` 啟動服務；每支是獨立的 ELF、自己的位址空間、自己的狀態圖。寫法見 `zeton/service.h`，範例是 `services/demo`
- 直譯器只有一份（`libscxml.img`，在 z-init.elf 裡），唯讀映射到每支服務的 `0x3F_0000_0000`，經開頭的函式表呼叫（`zeton/scxml/api.h`）。改了表的順序或結構要加 `kApiVersion`
- 服務之間的 `<send target="#z-x">` 走直接的通道，不經過 z-init；要先在 `services.xml` 寫 `<send to="z-x"/>`（建置時 `scxml-check` 會比對）。對方起來、死掉會收到 `peer.up.*`、`peer.down.*`。測試服務是 `services/peer`
- 每支服務有 4 頁不屬於它自己：狀態頁、除錯頁、兩條事件通道。服務死了還在，z-init 用狀態頁和 statemap 說出當在哪個 state
- z-init 自己也是圖驅動：`z-init.scxml`（主／備）一張、`z-service.scxml` 每支服務一份。改流程先改圖，動作在 `main.cpp`、`life.cpp`
- z-init 用到的權能格全部是固定的（`services/init/init.h`），服務重啟、備援接手都不靠記憶體裡記的東西
- 服務表每一筆有檢查碼；動手前先寫「準備」和第幾次。備援接手時，做到一半或檢查碼不對的先隔離
- z-debugd（`services/debugd`）負責序列埠和核心日誌，並把每支服務的飛行紀錄轉進 trace 裝置。日誌環的格式是 `zeton/abi.h` 的 `KlogCtl`，飛行紀錄是 `service_abi.h` 的 `Flight`。它死了或卡住時核心自己接著印
- 主的 62 級、備的 63 級。執行緒物件留著重用，重建的備援才會是 63 級

## IPC（`kernel/core/ipc.cpp`、`include/zeton/ipc.h`）
- 系統呼叫都從 `ipc::enter` 進來：先試快速路徑（`Call`、`ReplyRecv` 而且對方已經在等），做不到就什麼都不改，交給 `trap_syscall`
- 兩條路的結果必須一樣；改了任何一邊都要跑 `kernel/test/host/run.sh`（`ipc_test.cpp` 對答案）
- Notification 的前半和 Endpoint 一樣，共用佇列；故障訊息是核心替那條執行緒做的一次 `Call`（`Thread::faulting`：它的暫存器是現場，不能抄也不能寫）
- `Thread::slow`：下次 `ReplyRecv` 不能走快速路徑（有訊號沒收，或欠的是故障的回覆）。新增會影響收訊息的功能時，設這個旗標就好，不用在快速路徑加檢查
- 中斷線（`kernel/core/irq.cpp`）：遮住 → 訊號 → 驅動 `IrqAck`。綁定的 Notification 是 `KernelRoot::irq_table` 裡的真權能，撤銷得到
- 指令數由 J.A.R.V.I.S 的 `emulator/tests/zeton-mm.test.mjs` 量，超過 220 就失敗
- 執行緒每次改狀態都要是 `kernel/thread.scxml` 上的一條轉移，主機端測試會對；改狀態機先改圖
- `KernelRoot` 裡大的表放最後，常用欄位才能一條指令讀到

## 模組模型
- 每個模組 = SCXML 狀態圖 + IPC 端點（之後加上可執行映像）
- 服務名稱（圖名、檔名）有 `z-` 前綴，程式裡的模組名沒有：`z-gfx` 的動作登記成 `ZETON_STATE_ACTION(gfx, …)`。登記了卻沒有對應的圖，開機時會印 `[module] WARNING`
- 模組只透過 IPC 溝通；SCXML `<send>` 轉成 `ipc::Message`
- 故障流程：模組回報 → AI supervisor 診斷 → 產生修正 → `module::reload()`

## state ↔ ELF section
- 程式：`.zeton.text.<模組>.<state>`；state 私有資料：`.zeton.data.<模組>.<state>`；模組 datamodel：`.zeton.model.<模組>`
- linker script 不列出這些名稱 → 連結器各自輸出成 section（orphan），保留每個 state 的位址範圍
- `.rodata` 結尾頁對齊，可寫的 model / data 才不會和唯讀資料共用一頁
- `zeton-statemap` 產生 `kernel.statemap`（格式：`include/zeton/statemap.h`），loader 載入為開機檔
- 尚未做：每個 state 頁對齊與頁保護、state 層級熱替換（需 PIC 或固定插槽）

## SCXML 執行與 trace
- 每個 `*.scxml` 開機模組由 `libs/scxml` 的 `Chart` 執行；`kernel.scxml` 驅動開機（進入 state 時呼叫 `ZETON_STATE_ACTION` 綁定的函式，做完由 kmain 送 `done`，動作也可以改報 `error.*`）
- 跨模組 `<send target="#模組名">` 由 module manager 放進對方的外部佇列，`run_pending()` 處理到穩定
- trace 裝置位址經 BootInfo 記憶體地圖（`MemoryType::TraceDevice`）告知 kernel，協定見 `include/zeton/trace.h`；
  Register 紀錄給出 SCXML 原文在 RAM 的位址，模擬器自己解析出同樣編號的狀態樹

## 熱重載與 AI supervisor
- `module::reload(index, 原文)`：先在新的 `Chart` 上載入，成功才取代（重新登記 trace、從初始狀態開始），失敗保留舊的；
  成功的原文成為「最後一份正常版本」（`restore()` 用）。arena 尚不回收舊的狀態圖
- 主機命令信箱（trace 裝置 +0x08..+0x14）：Reload、Event；bdm 每 10 ms 醒來看一次（這個裝置沒有中斷）
- `<send target="#_supervisor">` → `supervisor::on_event` 排入佇列，等所有狀態圖穩定後在 `run_pending` 處理
  （送出者當下還在執行，不能立刻重新載入它）
- supervisor：故障 → `report_fault` → 依 taiji 狀態選值班的 monitor（yang_monitors → yang，yin_monitors → yin）
  → `module.fault`；次數 ≤ 3 → `fix.ready`、`restore()`、`module.reloaded`；超過 → `fix.unknown`
- 之後把「診斷與修復」換成真正的 AI 模型，事件介面不變
