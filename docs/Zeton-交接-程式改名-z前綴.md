# 交接：服務名稱加 `z-` 前綴

> 給開發 Zeton 本體的對話。2026-12-23 由文件對話寫下，使用者要求。
> 狀態：**✅ 完成**（2026-12-23，Zeton `bdce590`）。驗收 1–5 都通過；J.A.R.V.I.S 的 `npm test` 只有一項失敗（CD 映像格式，`pc.test.mjs`），改名前就失敗，和這次無關。日誌開頭的服務名也一起改了：`[init]` → `[z-init]`。
> 依據：設計摘要 §13、階段一設計 §10.1。對照的版本是 Zeton `51b41a6`、J.A.R.V.I.S `c4a7950`。

## 範圍：只到服務這一層

**改的是服務對外的名稱**：執行檔檔名、狀態圖的檔名和 `name`、`<send>` 的對象、看板和 shell 顯示的服務名。

**服務裡面不改**：函式、變數、類別、巨集參數、section、目錄、原始檔檔名、state 名稱、事件名稱、註解。

## 什麼時候做

S7 開始之前，自己一個 commit。S7 會新增服務載入和看板，都會用到服務名稱，先改可以少改一次。

## 名稱對照

| 現在 | 改成 | 檔案 |
|---|---|---|
| init | `z-init` | `init.elf` → `z-init.elf` |
| gfx | `z-gfx` | `gfx.scxml` → `z-gfx.scxml` |
| net | `z-netd` | `net.scxml` → `z-netd.scxml` |
| taiji、yang、yin | `z-taiji`、`z-yang`、`z-yin` | `.scxml` 同樣加前綴 |
| kernel | **不改** | 核心不是服務 |

之後新增的服務一律 `z-` 開頭，第一支是 S7 的 `z-demo`。

## 要注意的一點：圖名和程式裡的名稱不再相同

`module_manager.cpp` 的 `hook_enter` 拿動作登記的模組名（`gfx`）和圖名（`z-gfx`）比對。**圖名改了而比對沒改，動作就不會執行，而且沒有錯誤訊息。**

- 比對時去掉圖名開頭的 `z-`。`ZETON_STATE_ACTION(gfx, …)`、`selftest.cpp` 都不用動。
- 圖名中間還有 `-` 的，程式裡寫成 `_`（之後的 `z-tensor-pool` → `tensor_pool`）。只看模組名，不要動 state 名稱。
- `tools/statemap` 不用改，故障日誌裡的 `gfx.<state>` 維持原樣：那是程式位置，不是服務名。
- 建議加一項檢查：登記的動作找不到對應的圖時，在日誌印警告。

## Zeton 版本庫

| 位置 | 要改的 |
|---|---|
| `CMakeLists.txt` | 狀態圖清單、複製到 ESP 的 `init.elf`、manifest 裡的 `"init.elf"` |
| `services/init/CMakeLists.txt` | 只改輸出檔名，target 和變數名稱不動 |
| `boot/uefi/main.cpp` | 載入路徑 `\Zeton\init.elf` 和開機檔名稱 |
| `boot/uefi/test/host/mock_uefi.cpp` | 預期的檔名 |
| `kernel/core/init.cpp` | 找開機檔用的檔名，和錯誤訊息裡的檔名 |
| `kernel/core/module_manager.cpp` | 上一節的比對 |
| `kernel/core/supervisor.cpp` | 用名稱找圖的字串：`"taiji"`、`"yang"`、`"yin"` |
| 五張 `.scxml` | 檔名、`name` 屬性；`taiji.scxml` 另有 `target="#yang"`、`"#yin"` |
| `scripts/test-qemu.sh` | `init.elf`、替換用的狀態圖檔名和 `name="gfx"`、`target="#gfx"`、「reloaded」「give up on」後面的模組名。`action gfx\.…` 不用改 |
| `README.md`、`docs/architecture.md` | 提到的檔名 |

## J.A.R.V.I.S 版本庫

| 位置 | 要改的 |
|---|---|
| `emulator/tests/zeton.test.mjs`、`zeton-mm.test.mjs` | 用來找模組的名稱、檔名、錯誤訊息的比對；變數名稱不用改 |
| `emulator/tests/scxml-editor-web.test.mjs` | `os/ai/taiji/taiji.scxml` 路徑 |
| `emulator/statecharts/layouts/taiji.json` | 改名 `z-taiji.json`，裡面的 `chart` 也改；不改的話排好的版面會不見 |
| `tools/scxml-editor/tests/` | 用到 `os/ai/taiji/taiji.scxml` 路徑的：`e2e/e2e.sh`、`e2e/vm.txt`、`ui/editing.txt` |
| `os` submodule | 指到改名後的 Zeton |

假 VM 的測試資料（`fake-vm.mjs`、`test_core.cpp` 裡的 `taiji`）只是自己對自己，不用改；和真的檔案對不上才改。

順序照設計摘要 §15：先 push Zeton，再改 J.A.R.V.I.S 並更新 submodule，兩邊同一次做完。

重建前刪掉 `build/`：loader 會載入 `modules\` 裡全部的 `.scxml`，新舊檔並存會跑出兩份模組。

## 驗收

1. `scripts/test-qemu.sh` 全部情境、`kernel/test/host/run.sh`、`boot/uefi/test/host/run.sh` 通過。
2. J.A.R.V.I.S 的 `npm test`、scxml-editor 的 `ctest` 通過。
3. 故意讓 gfx 的動作犯錯，動作真的有執行，而且 `z-gfx` 被重新載入。
4. 主控台按鍵列出的模組是 `kernel`、`z-gfx`、`z-netd`、`z-taiji`、`z-yang`、`z-yin`。
5. 更新本文件的狀態，和設計摘要 §13 的「程式還沒改」。
