# 交接：程式名稱全部加 `z-` 前綴

> 給開發 Zeton 本體的對話。2026-12-23 由文件對話寫下，使用者要求。
> 狀態：**⬜ 還沒做**。做完請把這行改成 ✅ 和 commit 編號。
> 依據：設計摘要 §13、階段一設計 §10.1。行號不列，對照的版本是 Zeton `51b41a6`、J.A.R.V.I.S `c4a7950`。

## 什麼時候做

S7 開始之前，自己一個 commit，不要和功能修改混在一起。S7 會新增服務載入、狀態頁、看板，全都會用到名稱，先改可以少改一次。

## 名稱對照

| 現在 | 改成 | 檔案 |
|---|---|---|
| init | `z-init` | `init.elf` → `z-init.elf` |
| gfx | `z-gfx` | `gfx.scxml` → `z-gfx.scxml` |
| net | `z-netd` | `net.scxml` → `z-netd.scxml` |
| taiji、yang、yin | `z-taiji`、`z-yang`、`z-yin` | `.scxml` 同樣加前綴 |
| kernel | **不改** | 核心不是服務 |

- 之後新增的服務一律 `z-` 開頭，第一支是 S7 的 `z-demo`。
- **目錄不改**（`services/init/`、`services/gfx/`、`services/net/`、`ai/…`），減少牽動。
- 設計文件內文也已經全部寫成 `z-init`；日誌、錯誤訊息、註解裡指這支程式的 init 一起改。

不要改的：事件名稱（`taiji.role.monitor`、`nic.attached`…）、state 名稱（`yang_monitors`…）、`#_supervisor`、巨集與命名空間。

## 最容易出錯的地方：`-` 和 `_`

C++ 識別字不能有 `-`，所以巨集寫 `ZETON_STATE_ACTION(z_gfx, …)`，產生的字串是 `z_gfx`，但狀態圖的名稱是 `z-gfx`。**直接比對會不相等，動作不會執行，而且沒有錯誤訊息。**

- `module_manager.cpp` 的 `hook_enter` 拿 `act->module` 和圖名比對：要把 `_` 當成 `-`。
- `tools/statemap` 從 section 名稱取模組名：輸出時把 `_` 換成 `-`，故障才會印出 `z-gfx.state`。
- **只換模組那一段**。state 名稱裡的 `_` 是真的底線（`boot_fb`、`test_null`），不能換。
- `state_section.h` 開頭的命名註解一起更新。
- 建議加一項檢查：登記的動作找不到對應的圖或 state 時，在日誌印警告。

## Zeton 版本庫

| 位置 | 要改的 |
|---|---|
| `CMakeLists.txt` | 狀態圖清單、複製 `init.elf` 到 ESP、manifest 裡的 `"init.elf"` |
| `services/init/CMakeLists.txt` | 輸出檔名 |
| `boot/uefi/main.cpp` | 載入路徑 `\Zeton\init.elf` 和開機檔名稱 |
| `boot/uefi/test/host/mock_uefi.cpp` | 預期的檔名 |
| `kernel/core/init.cpp`、`thread.h` | 找開機檔的名稱、錯誤訊息 |
| `kernel/core/supervisor.cpp` | `"taiji"`、`"yang"`、`"yin"` |
| `kernel/core/selftest.cpp` | `ZETON_STATE_TEXT(gfx, …)`、`ZETON_STATE_ACTION(gfx, …)` → `z_gfx` |
| `ai/taiji/taiji.scxml` | `target="#yang"`、`"#yin"` → `#z-yang`、`#z-yin` |
| 五張 `.scxml` | `name` 屬性、檔名 |
| `scripts/test-qemu.sh` | `-noinit` 情境、`mod_*` 情境裡的 `gfx`、比對日誌的字串 |
| `README.md`、`docs/architecture.md` | 提到的檔名 |

## J.A.R.V.I.S 版本庫

| 位置 | 要改的 |
|---|---|
| `emulator/tests/zeton.test.mjs`、`zeton-mm.test.mjs` | 模組名稱、`init.elf`、錯誤訊息的比對 |
| `emulator/tests/scxml-editor-web.test.mjs` | `os/ai/taiji/taiji.scxml` 路徑；假 VM 的 `taiji` 可以一起改 |
| `emulator/web/js/editor/main.js` | 註解裡的範例路徑 |
| `emulator/statecharts/layouts/taiji.json` | 改成 `z-taiji.json`，裡面的 `chart` 也改；不改的話使用者排好的版面會不見 |
| `tools/scxml-editor/tests/` | `e2e/e2e.sh`、`e2e/fake-vm.mjs`、`e2e/vm.txt`、`ui/editing.txt`、`test_core.cpp` |
| `os` submodule | 指到改名後的 Zeton |

順序照設計摘要 §15：先 push Zeton，再改 J.A.R.V.I.S 並更新 submodule，兩邊同一次做完，中間那段模擬器測試會失敗。

ESP 上的舊檔要清掉：重建後 `build/<架構>/esp/Zeton/` 裡不能同時有 `init.elf` 和 `z-init.elf`、`gfx.scxml` 和 `z-gfx.scxml`。loader 會把 `modules\` 裡的 `.scxml` 全部載入，新舊並存會跑出兩份模組。最簡單是刪掉 `build/` 重建。

## 驗收

1. `scripts/test-qemu.sh` 全部情境、`kernel/test/host/run.sh`、`boot/uefi/test/host/run.sh` 通過。
2. J.A.R.V.I.S 的 `npm test`、scxml-editor 的 `ctest` 通過。
3. 故意讓 `z-gfx` 的動作犯錯，日誌印出的是 `z-gfx.<state>`，不是 `z_gfx`。
4. 主控台按鍵列出的模組是 `kernel`、`z-gfx`、`z-netd`、`z-taiji`、`z-yang`、`z-yin`。
5. 更新本文件的狀態、設計摘要 §13 的「程式還沒改」。
