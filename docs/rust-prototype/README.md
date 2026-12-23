# Google AI 對話裡的 Rust 原型（ZeroN）

從 `Z-OS.html` 匯出（2026-12-23）。這是 AI 在對話中寫的程式碼，**只供對照，沒有併入 Zeton**（Zeton 用 C++20，見 `../Zeton-設計推演-2-Z-OS對話整理.md` §2）。

| 位置 | 內容 |
|---|---|
| `jarvis/` | 照對話裡的檔案結構組好的專案，100 個檔案，每個檔案取對話中最後的版本 |
| `blocks/` | 對話裡的程式碼區塊，照出現順序編號，保留所有舊版本 |

## 怎麼組出來的

- 照對話順序套用「直接貼出的檔案」和打包腳本 `unpack_zeron.py`、`pack_part2`–`pack_part26b`，後面的蓋掉前面的。
- 編號 192、193、216 不採用：那幾次輸出中斷，對話後來重做了（194＋196、217＋219）。
- `tools/` 的三支工具和 `tests/e2e_simulation`，後來的腳本只放了幾行的替身，這裡用較早的完整版本。
- 編號 110 的 `kernel/src/loader.rs` 沒有放進 `jarvis/`：後來改成 `loader/mod.rs`，兩個同時存在會編譯失敗。

## 哪些不是逐字原文

存檔的網頁把長腳本的後半段當成一般文字顯示，縮排、`<型別>` 和行尾的 `\` 因此遺失。

- **完整**（68 個）：內容來自沒有受損的程式碼區塊。
- **還原**（29 個）：全部或後半段從網頁文字還原。遺失的型別用其他版本的同一行，或 trait 定義補回；Rust 檔用 `rustfmt` 重新排版，所以排版和原文不同。
- 編輯器 `tools/zeron-scxml-editor/index.html` 的結尾標籤、`<\/script>` 跳脫字元是補上的，只檢查過 JavaScript 語法。
- **替代**（3 個）：`z_npud`／`z_hald`／`z_actd.scxml` 的標籤整個被網頁吃掉，改放對話裡同一支服務較早的 `npud`／`hald`／`actd.scxml`。state 編號可能和 `build.rs` 預期的不同。

## 檢查結果

- 所有 `.rs` 都通過語法檢查，`.scxml`、`.toml`、`.py` 都能解析。
- `cargo check`（x86_64 Linux 主機）通過：`zeron-syscall`、`zeron-scxml`、`zeron-tiny-infer`、`z-init`、`z-npud`、`z-agentd`、`z-shell`、`zeron-scxmlc`、`zeron-scdb`。
- 不通過，錯誤在原文裡就有，沒有替它改：
  - `zeron-kernel`：`initrd_elf.rs` 用到的 `map_4k_in_pml4` 在最後一版 `vspace.rs` 已經拿掉；`Stack16K`、`AlignedPage` 少了 `Clone, Copy`。
  - `zeron-e2e-sim`：`run_pipeline_frame` 同時借用兩次 `hal_to_npu`。
  - 命名空間網址都寫成 `http://w3.org`（SCXML、SVG 都不對）：編輯器的 SVG 圖因此畫不出來，嚴格的 SCXML 解析器也會拒絕。
- **沒有驗證**：裸機編譯、連結、開機。ARM64、RISC-V 專用的程式只檢查過語法。
- 以下目錄不在 `Cargo.toml` 的成員裡，也沒有編譯過：`z-hald`、`z-actd`、`z-debugd`（只有一個模組）、`z-linux-shim`、`zeron-tensor-ring`。

## 檔案來源

| 檔案 | 區塊 | 備註 |
|---|---|---|
| `.cargo/config.toml` | 194 |  |
| `.github/workflows/ci.yml` | 129 |  |
| `Cargo.toml` | 212 |  |
| `Makefile` | 214 | 還原 |
| `boot/bios_stage1.S` | 077 |  |
| `bootstrap_and_test.sh` | 065 |  |
| `compat/z-linux-shim/Cargo.toml` | 140 |  |
| `compat/z-linux-shim/linux_shim.scxml` | 092 |  |
| `compat/z-linux-shim/src/main.rs` | 094 |  |
| `compat/z-linux-shim/src/syscall_table.rs` | 093 |  |
| `kernel/Cargo.toml` | 194 |  |
| `kernel/build.rs` | 194 |  |
| `kernel/src/arch/aarch64/boot.S` | 194 |  |
| `kernel/src/arch/aarch64/exception.rs` | 214 | 還原 |
| `kernel/src/arch/aarch64/linker_aarch64.ld` | 194 |  |
| `kernel/src/arch/aarch64/mmu.rs` | 217 | 還原 |
| `kernel/src/arch/aarch64/mod.rs` | 207 |  |
| `kernel/src/arch/aarch64/timer.rs` | 207 |  |
| `kernel/src/arch/aarch64/uart.rs` | 214 | 還原 |
| `kernel/src/arch/mod.rs` | 194 |  |
| `kernel/src/arch/riscv64/boot.S` | 194 |  |
| `kernel/src/arch/riscv64/mmu.rs` | 217 | 還原 |
| `kernel/src/arch/riscv64/mod.rs` | 207 |  |
| `kernel/src/arch/riscv64/timer.rs` | 207 |  |
| `kernel/src/arch/riscv64/trap.rs` | 214 | 還原 |
| `kernel/src/arch/riscv64/uart.rs` | 214 | 還原 |
| `kernel/src/arch/x86_64/ap_trampoline.S` | 194 | 還原 |
| `kernel/src/arch/x86_64/bios_stage1.S` | 152 |  |
| `kernel/src/arch/x86_64/boot.S` | 194 | 還原 |
| `kernel/src/arch/x86_64/idt.rs` | 212 |  |
| `kernel/src/arch/x86_64/keyboard.rs` | 212 |  |
| `kernel/src/arch/x86_64/mod.rs` | 212 |  |
| `kernel/src/arch/x86_64/sched.rs` | 212 | 還原 |
| `kernel/src/arch/x86_64/smp.rs` | 194 | 還原 |
| `kernel/src/arch/x86_64/syscall.rs` | 214 | 還原 |
| `kernel/src/arch/x86_64/uart.rs` | 214 | 還原 |
| `kernel/src/arch/x86_64/vga.rs` | 194 | 還原 |
| `kernel/src/arch/x86_64/vspace.rs` | 217 |  |
| `kernel/src/hal/mod.rs` | 217 |  |
| `kernel/src/initrd.rs` | 109 |  |
| `kernel/src/initrd_elf.rs` | 194 | 還原 |
| `kernel/src/linker.ld` | 194 |  |
| `kernel/src/linker_bios.ld` | 147 |  |
| `kernel/src/linker_x86_64.ld` | 194 |  |
| `kernel/src/loader/mod.rs` | 207 |  |
| `kernel/src/main.rs` | 219 | 還原 |
| `kernel/src/mm/mod.rs` | 217 |  |
| `kernel/src/sched/mod.rs` | 219 |  |
| `kernel/src/syscall_dispatch.rs` | 219 | 還原 |
| `libs/zeron-scxml/Cargo.toml` | 194 |  |
| `libs/zeron-scxml/src/lib.rs` | 194 |  |
| `libs/zeron-syscall/Cargo.toml` | 194 |  |
| `libs/zeron-syscall/src/lib.rs` | 203 | 還原 |
| `libs/zeron-tensor-ring/Cargo.toml` | 140 |  |
| `libs/zeron-tensor-ring/src/lib.rs` | 140 | 還原 |
| `libs/zeron-tiny-infer/Cargo.toml` | 194 |  |
| `libs/zeron-tiny-infer/src/lib.rs` | 194 |  |
| `servers/user_aarch64.ld` | 209 |  |
| `servers/user_riscv64.ld` | 209 |  |
| `servers/user_x86_64.ld` | 196 |  |
| `servers/z-actd/Cargo.toml` | 140 |  |
| `servers/z-actd/actd.scxml` | 132 |  |
| `servers/z-actd/build.rs` | 140 |  |
| `servers/z-actd/src/main.rs` | 140 | 還原 |
| `servers/z-actd/z_actd.scxml` | 132 | 替代 |
| `servers/z-agentd/Cargo.toml` | 196 |  |
| `servers/z-agentd/agentd.scxml` | 118 |  |
| `servers/z-agentd/build.rs` | 196 |  |
| `servers/z-agentd/src/main.rs` | 212 | 還原 |
| `servers/z-agentd/z_agentd.scxml` | 175 |  |
| `servers/z-debugd/src/scxml_dbg.rs` | 052 |  |
| `servers/z-hald/Cargo.toml` | 140 |  |
| `servers/z-hald/build.rs` | 140 |  |
| `servers/z-hald/hald.scxml` | 130 |  |
| `servers/z-hald/src/main.rs` | 140 | 還原 |
| `servers/z-hald/z_hald.scxml` | 130 | 替代 |
| `servers/z-init/Cargo.toml` | 196 |  |
| `servers/z-init/build.rs` | 196 |  |
| `servers/z-init/src/fb_console.rs` | 068 |  |
| `servers/z-init/src/font8x8.rs` | 073 |  |
| `servers/z-init/src/main.rs` | 196 | 還原 |
| `servers/z-init/src/wireframe3d.rs` | 074 |  |
| `servers/z-init/z_init.actions.json` | 101 |  |
| `servers/z-init/z_init.scxml` | 196 |  |
| `servers/z-npud/Cargo.toml` | 196 |  |
| `servers/z-npud/build.rs` | 196 |  |
| `servers/z-npud/npud.scxml` | 116 |  |
| `servers/z-npud/src/main.rs` | 196 | 還原 |
| `servers/z-npud/z_npud.scxml` | 116 | 替代 |
| `servers/z-shell/Cargo.toml` | 212 | 還原 |
| `servers/z-shell/src/main.rs` | 219 | 還原 |
| `tests/e2e_simulation/Cargo.toml` | 196 |  |
| `tests/e2e_simulation/src/main.rs` | 152 | 還原 |
| `tools/build_bios.py` | 147 |  |
| `tools/pack_initrd.py` | 196 |  |
| `tools/zeron-scdb/Cargo.toml` | 140 |  |
| `tools/zeron-scdb/src/main.rs` | 053 |  |
| `tools/zeron-scxml-editor/index.html` | 054 | 還原 |
| `tools/zeron-scxmlc/Cargo.toml` | 140 |  |
| `tools/zeron-scxmlc/src/main.rs` | 047 | 還原 |

## 區塊索引

`tail` 是接在後面、被網頁當成文字的那一段。

| 編號 | 檔案 | 所在標題 |
|---|---|---|
| 000 | `000.txt` | 一、 arch/ 目錄結構規劃 |
| 001 | `001.rs` | 二、 核心 arch/ HAL 介面定義（Rust 風格規格） |
| 002 | `002.mmd` | 一、 ZeroN 跨平台執行架構圖（Personality & Translation Layer） |
| 003 | `003.mmd` | 一、 z-linux-shim 跨平台系統呼叫攔截流程圖 |
| 004 | `004.txt` | 二、 ZeroN OS 完整專案目錄結構規劃 |
| 005 | `005.mmd` | 2. 整體分層系統架構 (System Architecture) |
| 006 | `006.mmd` | 4. 毫秒級冷開機時序瀑布圖 (Boot Waterfall) |
| 007 | `007.toml` | 1. kernel/Cargo.toml |
| 008 | `008.ld` | 2. kernel/src/linker.ld（RISC-V 64 實體記憶體配置，OpenSBI 預設跳轉位址為 0x80200000） |
| 009 | `009.txt` | 3. kernel/src/arch/riscv64/boot.S（關中斷、設定 64KB 啟動堆疊、跳轉 Rust） |
| 010 | `010.rs` | 4. kernel/src/arch/riscv64/uart.rs（輪詢式 NS16550 Early UART 驅動） |
| 011 | `011.rs` | 5. kernel/src/main.rs（微核心主入口與零拷貝張量描述符原型） |
| 012 | `012.mk` | 6. Makefile（本機一鍵編譯與 QEMU 模擬器啟動腳本） |
| 013 | `013.sh` | 五、 本機快速跑起來的 3 個指令 |
| 014 | `014.mmd` | Linux Kernel Space 與 User Space 完整結構圖 |
| 015 | `015.txt` | 看懂這張圖的 3 個關鍵結構重點 |
| 016 | `016.txt` | 一、 虛擬位址 vs. 實體位址：雙軌映射全景圖 |
| 017 | `017.txt` | 三、 CPU 硬體 MMU 是如何把一個 64-bit 虛擬位址翻譯出來的？ |
| 018 | `018.txt` | 一、 Windows（NT Kernel）記憶體映射機制 |
| 019 | `019.txt` | 二、 macOS（XNU 混合核心）記憶體映射機制 |
| 020 | `020.mmd` | 一、 ZeroN OS 的「SCXML 驅動開發工作流」架構圖 |
| 021 | `021.scxml` | 1. servers/z-npud/npud.scxml（流程架構定義） |
| 022 | `022.rs` | 2. 自動生成的 Rust 狀態機骨架 + 你只需補上的 State 業務邏輯（servers/z-npud/src/main.rs） |
| 023 | `023.mmd` | 一、 雙模 SCXML 載入架構圖（AOT 內建 ＋ 載入期熱替換） |
| 024 | `024.rs` | 1. libs/zeron-scxml/src/lib.rs（支援內建＋載入期熱替換的狀態機引擎） |
| 025 | `025.rs` | 2. 服務端使用方式（例如 servers/z-npud/src/main.rs） |
| 026 | `026.mmd` | 一、 SCXML 語意級除錯架構圖（與 z-debugd 連動） |
| 027 | `027.rs` | 三、 可直接整合進 zeron-scxml 的語意除錯擴充程式碼 |
| 028 | `028.rs` | 在狀態機 dispatch 中嵌入 4 個語意鉤子： |
| 029 | `029.scxml` | 二、 在 .scxml 裡定義 <z:brk/> 的標準寫法（完全符合 W3C 規範） |
| 030 | `030.txt` | 一、 檔案配置與執行架構 |
| 031 | `031.rs`＋tail | 二、 servers/z-npud/build.rs 完整原型程式碼 |
| 033 | `033.txt` | 一、 微核心與第一個 SCXML 服務（z-init）的交棒時序 |
| 034 | `034.rs` | 二、 微核心 Sv39 頁表建立與 sret 跳轉 User Space 核心程式碼 |
| 035 | `035.txt` | 一、 更新後的架構演進與 arch/ 目錄調整 |
| 036 | `036.ld` | 1. kernel/src/linker_x86_64.ld（x86_64 實體與高半部配置，標準載入位址 1MB = 0x100000） |
| 037 | `037.S` | 2. kernel/src/arch/x86_64/boot.S（Multiboot2 標頭 ＋ 32-bit 切換至 64-bit Lon |
| 038 | `038.rs` | 3. kernel/src/arch/x86_64/uart.rs（x86_64 標準 COM1 序列埠 0x3F8 Port I/O 驅動 |
| 039 | `039.rs` | 4. x86_64 跳轉進入 User Space（Ring 3）的 iretq 核心原語 |
| 040 | `040.mk` | 5. 更新版 Makefile（x86_64 編譯與 QEMU 啟動） |
| 041 | `041.scxml` | 一、 servers/z-init/z_init.scxml（開機編排狀態圖） |
| 042 | `042.rs` | 二、 servers/z-init/src/main.rs（x86_64 入口與 Rust 填碼骨架） |
| 043 | `043.txt` | 一、 雙重使用模式的 zeron-scxmlc 工具架構 |
| 044 | `044.sh` | 二、 tools/zeron-scxmlc 獨立轉換器使用範例 |
| 045 | `045.txt` | 一、 工具目錄與資料流定位 |
| 046 | `046.toml` | 二、 tools/zeron-scxmlc/Cargo.toml |
| 047 | `047.rs`＋tail | 三、 tools/zeron-scxmlc/src/main.rs（完整零依賴 CLI 原始碼） |
| 049 | `049.sh` | 三、 tools/zeron-scxmlc/src/main.rs（完整零依賴 CLI 原始碼） |
| 050 | `050.sh` | 三、 tools/zeron-scxmlc/src/main.rs（完整零依賴 CLI 原始碼） |
| 051 | `051.mmd` | 一、 SCXML 除錯器雙端運作架構圖 |
| 052 | `052.rs` | 二、 目標端：servers/z-debugd/src/scxml_dbg.rs（z-debugd SCXML 除錯器模組） |
| 053 | `053.rs` | 三、 開發機端：tools/zeron-scdb/src/main.rs（SCXML 互動式除錯控制台） |
| 054 | `054.html`＋tail | 一、 零依賴單檔版 tools/zeron-scxml-editor/index.html（直接用瀏覽器打開就能用！） |
| 056 | `056.txt` | 一、 z-tensor-pool 跨行程零拷貝記憶體佈局圖 |
| 057 | `057.rs` | 二、 libs/zeron-tensor-ring/src/lib.rs（完整無鎖環形佇列實作） |
| 058 | `058.txt` | 一、 x86_64 系統呼叫與斷點接管全景圖 |
| 059 | `059.rs` | 二、 kernel/src/arch/x86_64/syscall.rs（MSR 設定、組語入口與 Fastpath IPC 分派） |
| 060 | `060.rs` | 三、 kernel/src/arch/x86_64/idt.rs（接住 SCXML <z:brk/> 與 int3 的 #BP 斷點處理器） |
| 061 | `061.rs` | 四、 User Space 端呼叫微核心的極簡內嵌組語（libs/zeron-syscall/src/lib.rs） |
| 062 | `062.txt` | 一、 ZeroN OS (jarvis/) 完整 Cargo Workspace 專案樹 |
| 063 | `063.toml` | 二、 頂層 Cargo.toml（Workspace 總管配置） |
| 064 | `064.mk` | 三、 頂層 Makefile（一鍵建置與測試指令集） |
| 065 | `065.sh` | 四、 一鍵自動化建立與全系統整合測試腳本（bootstrap_and_test.sh） |
| 066 | `066.txt` | 一、 微核心與 z-init 的「零驅動螢幕直通」架構 |
| 067 | `067.rs` | 1. 在 BootInfo 加入螢幕幀緩衝區描述符 |
| 068 | `068.rs` | 三、 servers/z-init/src/fb_console.rs（純 no_std 極簡螢幕繪圖與文字輸出模組） |
| 069 | `069.mmd` | 一、 統一版 z-tensor-pool 雙通道資料流架構圖 |
| 070 | `070.rs` | 二、 在 zeron-tensor-ring 中擴充「螢幕畫布槽位（Display Surface）」支援 |
| 071 | `071.rs` | 在 UnifiedBufferDesc 中擴充 3D 渲染支援 |
| 072 | `072.S` | 一、 kernel/src/arch/x86_64/boot.S（加入 Multiboot2 Framebuffer 請求 Tag = 5） |
| 073 | `073.rs` | 二、 servers/z-init/src/font8x8.rs（完整 95 個可印 ASCII 字元 0x20～0x7E 點陣表） |
| 074 | `074.rs` | 三、 servers/z-init/src/wireframe3d.rs（純 no_std 3D 線框光柵化器，直接渲染至 z-tensor |
| 075 | `075.mk` | 四、 更新 Makefile 新增 run-gui 啟動指令 |
| 076 | `076.txt` | 一、 Legacy BIOS（16-bit）vs. Multiboot2（32-bit）啟動鏈路對比 |
| 077 | `077.S` | 二、 實戰：不依賴 GRUB 的 Legacy BIOS 兩階段引導程式（boot/bios_stage1.S） |
| 078 | `078.sh` | 三、 傳統 BIOS 開機時的 3 個關鍵注意事項 |
| 079 | `079.ld` | 一、 新增 Legacy BIOS 專用連結腳本：kernel/src/linker_bios.ld |
| 080 | `080.mk` | 二、 更新後的完整頂層 Makefile（整合 make run-bios-gui） |
| 081 | `081.txt` | 一、 kernel/src/arch/aarch64/ 目錄結構 |
| 082 | `082.ld` | 二、 kernel/src/arch/aarch64/linker_aarch64.ld（ARM64 連結腳本） |
| 083 | `083.S` | 三、 kernel/src/arch/aarch64/boot.S（EL2 ➔ EL1 特權級降級與早期啟動） |
| 084 | `084.rs` | 四、 kernel/src/arch/aarch64/uart.rs（ARM PrimeCell PL011 輪詢式 UART 驅動） |
| 085 | `085.rs` | 五、 kernel/src/arch/aarch64/mmu.rs（ARM64 硬體雙頁表 TTBR0_EL1 / TTBR1_EL1） |
| 086 | `086.rs` | 六、 kernel/src/arch/aarch64/exception.rs（VBAR_EL1 例外向量表：svc #0 系統呼叫與 br |
| 087 | `087.mk` | 七、 在 Makefile 中加入 ARM64 建置與 QEMU 測試指令 |
| 088 | `088.rs` | 二、 kernel/src/arch/riscv64/trap.rs（stvec 例外入口：ecall 系統呼叫與 ebreak SCXML |
| 089 | `089.rs` | 三、 kernel/src/arch/mod.rs（三架構大一統条件編譯分派中心） |
| 090 | `090.mk` | 四、 三架構大一統頂層 Makefile（一鍵建置與驗證三平台） |
| 091 | `091.txt` | 一、 z-linux-shim 雙重檔案配置 |
| 092 | `092.scxml` | 二、 compat/z-linux-shim/linux_shim.scxml（Linux 相容沙盒狀態圖） |
| 093 | `093.rs` | 三、 compat/z-linux-shim/src/syscall_table.rs（跨架構 Linux 系統呼叫轉譯引擎） |
| 094 | `094.rs` | 四、 compat/z-linux-shim/src/main.rs（SCXML 狀態機填碼主程式） |
| 095 | `095.toml` | 一、 更新後的頂層 Cargo.toml（納入 compat/z-linux-shim） |
| 096 | `096.mk` | 二、 更新後的完整頂層 Makefile（三架構大一統 ＋ z-linux-shim ＋ Legacy BIOS） |
| 097 | `097.mmd` | 2. 整體系統架構圖 (System Architecture) |
| 098 | `098.mmd` | 4. 全生命週期 SCXML 工具鏈與雙模執行引擎 |
| 099 | `099.txt` | 6. Cargo Workspace 專案結構與快速開始 |
| 100 | `100.sh` | 常用建置與測試指令 |
| 101 | `101.json` | 一、 servers/z-init/z_init.actions.json（動作符號表） |
| 102 | `102.rs` | 二、 kernel/src/main.rs（三架構大一統微核心主入口） |
| 103 | `103.toml` | 三、 補齊各裸機套件的 Cargo.toml 膠水清單 |
| 104 | `104.toml` | 三、 補齊各裸機套件的 Cargo.toml 膠水清單 |
| 105 | `105.toml` | 三、 補齊各裸機套件的 Cargo.toml 膠水清單 |
| 106 | `106.toml` | 三、 補齊各裸機套件的 Cargo.toml 膠水清單 |
| 107 | `107.sh` | 四、 現在你可以直接執行一鍵全量建置與驗證！ |
| 108 | `108.txt` | 一、 極簡零依賴 InitRD 打包格式（.zimg）結構圖 |
| 109 | `109.rs` | 二、 kernel/src/initrd.rs（InitRD 歸檔解析器 ＋ ELF64 載入器） |
| 110 | `110.rs` | 三、 kernel/src/loader.rs（實體頁框配置器、真實分頁映射與 z-init 交棒執行器） |
| 111 | `111.py` | 四、 極簡打包工具腳本：tools/pack_initrd.py（將 z-init 等執行檔打包成 initrd.zimg） |
| 112 | `112.mk` | 一、 更新後的完整頂層 Makefile（整合 pack-initrd 與一鍵圖形啟動） |
| 113 | `113.rs` | 二、 在 kernel/src/main.rs 串接 InitRD 與 bootstrap_zinit_and_handoff |
| 114 | `114.sh` | 三、 一鍵體驗完整系統點火 |
| 115 | `115.mmd` | 一、 端到端零拷貝 AI 推理閉環時序圖 |
| 116 | `116.scxml` | 1. servers/z-npud/npud.scxml |
| 117 | `117.rs` | 2. servers/z-npud/src/main.rs（SCXML 填碼 ＋ ZeroCopyTensorRing 零拷貝對接） |
| 118 | `118.scxml` | 1. servers/z-agentd/agentd.scxml |
| 119 | `119.rs` | 2. servers/z-agentd/src/main.rs（SCXML 填碼 ＋ 安全護欄 ＋ 致動指令發送） |
| 120 | `120.toml` | 1. 更新 Cargo.toml members 清單 |
| 121 | `121.mk` | 2. 更新 Makefile 中的 USER_CRATES 與 pack_initrd.py 呼叫 |
| 122 | `122.txt` | 一、 專案目錄配置與頂層 Cargo.toml 加入測試成員 |
| 123 | `123.toml` | 1. tests/e2e_simulation/Cargo.toml |
| 124 | `124.rs`＋tail | 二、 tests/e2e_simulation/src/main.rs（完整端到端整合測試程式） |
| 126 | `126.txt` | 預期輸出報告範例 |
| 127 | `127.toml` | 一、 更新頂層 Cargo.toml（加入 tests/e2e_simulation） |
| 128 | `128.mk` | 二、 更新頂層 Makefile（新增 test-e2e 與 ci-local 總驗證指令） |
| 129 | `129.yml` | 三、 .github/workflows/ci.yml（GitHub Actions 全自動 CI 流水線） |
| 130 | `130.scxml` | 1. servers/z-hald/hald.scxml（感測器採集狀態機） |
| 131 | `131.rs` | 2. servers/z-hald/src/main.rs（z-hald 正式服務實作） |
| 132 | `132.scxml` | 1. servers/z-actd/actd.scxml（安全致動狀態機） |
| 133 | `133.rs` | 2. servers/z-actd/src/main.rs（z-actd 正式服務實作） |
| 134 | `134.mk` | 三、 同步更新頂層 Cargo.toml 與 Makefile（8 大服務全數納編） |
| 135 | `135.rs` | 一、 libs/zeron-tiny-infer/src/lib.rs（純 no_std 量化推論引擎核心） |
| 136 | `136.rs` | 二、 直接嵌入 servers/z-npud/src/main.rs 的 on_enter_inferencing() |
| 137 | `137.sh` | 一鍵建立完整 jarvis/ 專案樹與壓縮包腳本（unpack_zeron.sh） |
| 138 | `138.sh` | 使用方式與補充提示 |
| 139 | `139.py` | 一、 跨平台展開與打包腳本（unpack_zeron.py） |
| 140 | `140.py`＋tail | 一、 完整版 unpack_zeron.py |
| 142 | `142.py`＋tail | 二、 第二部分補充展開腳本：pack_part2_kernel_and_tools.py |
| 143 | `143.sh` | 一、 一步安裝全套 LLVM 裸機工具（Windows / macOS 通用） |
| 144 | `144.ps1` | 1. Windows（PowerShell / CMD）環境差異 |
| 145 | `145.sh` | 1. Windows（PowerShell / CMD）環境差異 |
| 146 | `146.toml` | 四、 最一勞永逸的作法：寫進 .cargo/config.toml |
| 147 | `147.py` | 一、 第三部分最終整合腳本：pack_part3_cross_platform.py |
| 148 | `148.sh` | 二、 一鍵生成最終完整壓縮包與啟動驗證 |
| 149 | `149.txt` | 1. cargo run --release -p zeron-e2e-sim（最穩、最快看到結果） |
| 150 | `150.txt` | 2. qemu-system-x86_64 ... -kernel .../zeron-kernel（微核心開機畫面） |
| 151 | `151.py` | 1. 確保新程式碼寫進 jarvis/ 並重新壓縮 |
| 152 | `152.py`＋tail | 一、 第四部分視覺與開機升級打包腳本：pack_part4_all_visuals.py |
| 154 | `154.py`＋tail | 一、 第五部分 Ring 3 實體跳轉與 syscall 打包腳本：pack_part5_ring3_zinit.py |
| 156 | `156.txt` | 一、 APIC Timer 搶佔式排程與 TCB 切換架構圖 |
| 157 | `157.py`＋tail | 二、 第六部分 APIC Timer 排程器打包腳本：pack_part6_preemptive_sched.py |
| 159 | `159.py`＋tail | 一、 第七部分獨立 CR3 頁表隔離打包腳本：pack_part7_cr3_isolation.py |
| 161 | `161.txt` | 一、 跨獨立 CR3 零拷貝共享記憶體映射拓撲圖 |
| 162 | `162.py`＋tail | 二、 第八部分跨 CR3 零拷貝共享張量池打包腳本：pack_part8_cross_cr3_shm.py |
| 164 | `164.py`＋tail | 一、 第九部分 #PF 故障隔離與熱重啟打包腳本：pack_part9_pf_self_healing.py |
| 166 | `166.txt` | 一、 跨獨立 CR3 真實量化推論資料流 |
| 167 | `167.py`＋tail | 二、 第十部分 Ring 3 真實 INT8 量化推論打包腳本：pack_part10_real_npu_infer.py |
| 169 | `169.py` | 二、 第十一部分 SMP 多核啟動打包腳本：pack_part11_smp_boot.py |
| 170 | `170.txt` | 三、 在 kernel/src/main.rs 掛接 SMP 喚醒呼叫 |
| 171 | `171.py`＋tail | 一、 第十二部分多核無鎖堆疊與 Core 1 綁定 z-npud 打包腳本：pack_part12_smp_npu_affinity.py |
| 173 | `173.py`＋tail | 二、 第十三部分 swapgs Per-CPU 隔離打包腳本：pack_part13_swapgs_percpu.py |
| 175 | `175.py`＋tail | 一、 第十四部分 SCXML 狀態機真正驅動打包腳本：pack_part14_scxml_driven_tasks.py |
| 177 | `177.txt` | 二、 怎麼補上「當機精準回報 State」？（只需 3 個小改動） |
| 178 | `178.py`＋tail | 二、 第十五部分當機狀態精準遙測打包腳本：pack_part15_crash_state_telemetry.py |
| 180 | `180.py`＋tail | 一、 第十六部分獨立 ELF64 進程拆解打包腳本：pack_part16_separate_elf_processes.py |
| 182 | `182.py`＋tail | 一、 第十七部分 z-init 監督者恢復打包腳本：pack_part17_zinit_supervisor.py |
| 184 | `184.txt` | 一、 雙生 z-init 狀態機演進與主備切換拓撲圖 |
| 185 | `185.py`＋tail | 二、 第十八部分雙生互備 z-init 打包腳本：pack_part18_twin_zinit_ha.py |
| 187 | `187.txt` | 二、 微核心熱更新（Live Kernel Swap）四步驟原理 |
| 188 | `188.txt` | 一、 微核心原地熱更新（Syscall 2）完整交棒時序 |
| 189 | `189.py`＋tail | 二、 第十九部分微核心熱更新打包腳本：pack_part19_live_kernel_update.py |
| 191 | `191.txt` | 一、 Kexec HandOver (KHO) 的四階段交棒原理 |
| 192 | `192.py`＋tail | 一、 全功能一鍵總腳本：build_full_zeron.py |
| 193 | `193.py`＋tail | 一鍵全功能展開與打包腳本：build_full_zeron.py |
| 194 | `194.py`＋tail | 二、 怎麼解決？（穩定成功的方法） |
| 196 | `196.py`＋tail | 二、 怎麼解決？（穩定成功的方法） |
| 198 | `198.sh` | 1. 編譯並啟動 ARM64（AArch64）核心 |
| 199 | `199.sh` | 2. 編譯並啟動 RISC-V 64 核心 |
| 200 | `200.py`＋tail | 二、 第二十部分 ARM64 分頁與 EL0 系統呼叫打包腳本：pack_part20_arm64_el0.py |
| 202 | `202.txt` | 二、 第二十部分 ARM64 分頁與 EL0 系統呼叫打包腳本：pack_part20_arm64_el0.py |
| 203 | `203.py`＋tail | 二、 第二十一部分 RISC-V 64 分頁與 U-Mode 系統呼叫打包腳本：pack_part21_riscv64_umode.py |
| 205 | `205.txt` | 二、 第二十一部分 RISC-V 64 分頁與 U-Mode 系統呼叫打包腳本：pack_part21_riscv64_umode.py |
| 206 | `206.txt` | 一、 跨平台共用層架構重構圖 |
| 207 | `207.py`＋tail | 二、 第二十二部分跨平台排程與載入器統一腳本：pack_part22_cross_arch_unified.py |
| 209 | `209.py`＋tail | 一、 第二十三部分三平台 100% 完整對齊腳本：pack_part23_full_parity.py |
| 211 | `211.txt` | 一、 PS/2 鍵盤硬體中斷與 Ring 3 z-shell 互動架構 |
| 212 | `212.py`＋tail | 二、 第二十四部分 PS/2 鍵盤驅動與互動式 z-shell 打包腳本：pack_part24_ps2_zshell.py |
| 214 | `214.py`＋tail | 完整版 pack_part25_unified_shell_hal.py（可直接存檔執行） |
| 216 | `216.py`＋tail | 二、 第二十六部分動態記憶體與頁框回收腳本：pack_part26_pmm_brk_mmap.py |
| 217 | `217.py`＋tail | 第一步腳本：pack_part26a_frame_allocator.py |
| 219 | `219.py`＋tail | 第一步腳本：pack_part26a_frame_allocator.py |
