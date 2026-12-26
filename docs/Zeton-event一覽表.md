# Zeton：event 一覽表

> 由 `docs/charts/check/events.py` 從 `include/zeton/msg/*.proto` 和 `.scxml` 自動產生，**不要手改**。圖或 `.proto` 改了就重跑。
>
> - **什麼時候**、**帶什麼**來自 `.proto`；**誰送、誰收**來自流程圖。寫「程式裡」的，是由程式直接送或收，圖上看不到。
> - 0 代表「沒說」，編號和次數都從 1 算起。一個 event 最多 40 bytes。
> - 規則在 `Zeton-階段二-服務骨架與除錯網設計.md` §4.2。

## 1. 服務之間的 event

共 139 個。

**`agent`**：z-agent（z-yang、z-yin）送的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `agent.propose` | 提案：換回內建的圖 | `service`：哪一支服務 | `z-agent` | `z-fix` |

**`app`**：z-app 送的：一支一般程式（z-appd 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `app.ask` | 要你同意。內容放在共用記憶體，每 5 秒說一次 | `request`：哪一件，同一件用同一個編號<br>`content`：內容的檢查碼<br>`app`：哪一支程式 | `z-app` | `z-win` |
| `app.withdraw` | 不用問了 | `request`：哪一件 | `z-app` | `z-ask` |
| `app.quit` | 請這支程式結束 | — | `z-app` | `chat` |
| `app.failed` | 開不起來，或當掉了 | `app`：哪一支程式<br>`reason`：為什麼 | `z-app` | `z-desk` |

**`appd`**：z-appd 送的：開程式、收程式

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `appd.none` | 程式全部結束了 | `round`：回答第幾次登出 | `z-appd` | `z-desk` |
| `appd.kept` | 有一支不關，所以不登出 | `round`：回答第幾次登出<br>`app`：哪一支 | `z-appd` | `z-desk` |

**`ask`**：z-ask 送的：要你同意的結果（z-win 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `ask.accepted` | 同意 | `request`：哪一件<br>`content`：畫面上寫的那份內容的檢查碼；和現在要的不一樣就不算 | `z-ask` | `z-app`、`z-errand` |
| `ask.refused` | 不同意，或沒有人按 | `request`：哪一件 | `z-ask` | `z-app`、`z-errand` |

**`assistd`**：z-assistd 送的：助手的主圖

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `assistd.none` | 助手關著，現在不能問 | — | `z-assistd` | `chat`、`z-prompt`、`z-report`、`z-work` |
| `assistd.written` | 通知寫好了，內容在共用記憶體；只能顯示 | `notice`：哪一則；對不上的不理 | `z-assistd` | `z-report` |

**`cap`**：權能變了（z-init 送給正在跑的服務）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `cap.added` | 執行中加入了一支服務，你和它可以往來了。它起來時另外會收到 peer.up.<名稱> | `service`：哪一支服務 | 程式裡 | 程式裡 |

**`chart`**：z-chart 送的：在螢幕上畫流程圖的那支，只送給叫起它的 z-session

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `chart.want` | 問要看哪一張 | — | `z-chart` | `z-session` |
| `chart.failed` | 不能畫 | `reason`：為什麼 | `z-chart` | `z-session` |

**`client`**：一般程式送給 z-win、z-appd 的。每支程式都會送，所以不照送的那支取名；內容一律不可信

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `client.picture` | 畫好一張 | `window`：哪個視窗<br>`serial`：第幾張 | 程式裡 | `z-window` |
| `client.asking` | 有東西還沒存，正在問人 | `window`：哪個視窗；沒說就是整支程式 | `chat` | `z-app`、`z-window` |
| `client.kept` | 人說不關了 | `window`：哪個視窗；沒說就是整支程式 | `chat` | `z-app`、`z-window` |
| `client.closed` | 視窗關好了 | `window`：哪個視窗 | `chat` | `z-window` |

**`cmd`**：命令：好幾支都能下（z-shell、gdb、z-fix……），所以不照送的那支取名

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `cmd.gdb` | 用 gdb 看一支服務 | `service`：哪一支服務<br>`wire`：走哪一條除錯線，1 是網路；沒說就是序列埠 | 程式裡 | `z-debugd`、`z-wire` |
| `cmd.restart` | 重啟它 | `service`：哪一支服務 | `z-drain`、`z-fix`、`z-gdb`、`z-handover`、`z-screen`、`z-target`、`z-update` | `z-service`、`z-target` |
| `cmd.connect` | 打開一條除錯線（netdebug on）；已經開著就重新載入 | `wire`：哪一條，1 是網路 | 程式裡 | `z-wire` |
| `cmd.disconnect` | 關掉一條除錯線（netdebug off） | `wire`：哪一條，1 是網路 | 程式裡 | `z-wire` |
| `cmd.memtest` | 閒的時候慢慢測空的記憶體（mem test） | — | 程式裡 | `z-memcheck` |
| `cmd.memtest_off` | 不測了（mem test off） | — | 程式裡 | `z-memcheck` |
| `cmd.web_on` | 讓瀏覽器連進來（web on）；已經開著就改成新的設定 | `anyone`：1 是外面也收；沒說就只收區域網路 | 程式裡 | `z-webd` |
| `cmd.web_off` | 不讓人連進來（web off），連著的都斷掉 | — | 程式裡 | `z-webd` |
| `cmd.notify_on` | 打開往外送通知（notify on）；網址另外存在設定裡，不放在這裡 | — | 程式裡 | `z-courier` |
| `cmd.notify_off` | 不往外送（notify off） | — | 程式裡 | `z-courier` |

**`dbgnet`**：z-dbgnet 送的：用網路除錯

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `dbgnet.query` | 問網路通了沒 | — | `z-dbgnet` | `z-netd` |

**`desk`**：z-desk 送的：桌面和 Dock

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `desk.open` | 要開一支程式 | `app`：清單裡的第幾支<br>`item`：用它打開哪個檔案，z-desk 交出來的編號；沒說就是只開程式<br>`talk`：接著哪一個對話（chat 用）；沒說就是新的 | `z-desk` | `z-appd` |
| `desk.quit` | 要登出：全部結束。每 5 秒說一次；20 秒沒說就當成不登出了 | `round`：第幾次登出，分辨是不是同一次 | `z-desk` | `z-appd` |
| `desk.stay` | 不登出了 | `round`：第幾次登出 | `z-desk` | `z-appd` |
| `desk.power` | 在選單按了關機或重開機 | `kind`：關機還是重開機；沒說就不做 | `z-desk` | `z-power` |
| `desk.kept` | 為了關機在登出，但人說不關了 | `round`：第幾次關機；對不上的不理 | `z-desk` | `z-power` |

**`disk`**：z-disk 和驅動之間。驅動不只一種（z-blkd、z-usbblkd），說的話都一樣，所以不照送的那支取名

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `disk.query` | 問磁碟好了沒 | `disk`：第幾顆 | `z-disk` | `z-blkd`、`z-usbblkd` |
| `disk.ready` | 磁碟好了 | `disk`：第幾顆<br>`times`：第幾次準備好；之後每個讀寫都要帶著它 | `z-blkd`、`z-stick` | `z-disk` |
| `disk.lost` | 磁碟在重設，等一下可能回來 | `disk`：第幾顆<br>`times`：第幾次準備好的那次不能用了 | `z-blkd`、`z-stick` | `z-disk` |
| `disk.gone` | 隨身碟被拔掉 | `disk`：第幾顆<br>`times`：哪一次的那支 | `z-stick` | `z-disk` |
| `disk.none` | 沒有這顆磁碟，或放棄了 | `disk`：第幾顆 | `z-blkd`、`z-usbblkd` | `z-disk` |

**`drain`**：z-drain 送的：新舊並存的換版，送給同一支服務的兩版

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `drain.start` | 新的連線改給另一版了，做完手上的就好 | `round`：第幾句。再說一次用同一個；收到就抄進狀態頁，z-init 看得到聽到哪一句 | `z-drain` | `z-tlsd` |
| `drain.undo` | 換回來，又由你收新的連線 | `round`：第幾句。再說一次用同一個；收到就抄進狀態頁，z-init 看得到聽到哪一句 | `z-drain` | `z-tlsd` |

**`engine`**：z-engine 送的：一種輸入法現在能不能用（z-imed 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `engine.query` | 問那支輸入法好了沒 | — | `z-engine` | `z-ime` |

**`errand`**：z-errand 送的：替助手做一件事（z-shell 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `errand.review` | 請太極看一件會改東西的事；內容放在共用記憶體，固定格式 | `errand`：哪一件<br>`content`：內容的檢查碼 | `z-errand` | `z-review` |
| `errand.ask` | 要你同意。內容是真正要執行的命令，每 5 秒說一次 | `request`：第幾次問；內容改過就換一個新的，不然會拿到上次的答案<br>`content`：內容的檢查碼 | `z-errand` | `z-win` |
| `errand.withdraw` | 不用問了 | `request`：哪一件 | `z-errand` | `z-ask` |
| `errand.result` | 有結果了，細節在共用記憶體 | `errand`：哪一件<br>`kind`：怎麼樣了 | `z-errand` | `z-talk`、`z-work` |

**`fix`**：z-fix 送的：提案的結果

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `fix.accepted` | 提案撐過試用 | `service`：哪一支服務 | `z-fix` | `z-agent` |
| `fix.rejected` | 提案不行 | `service`：哪一支服務 | `z-fix` | `z-agent` |

**`fontd`**：z-fontd 送的：畫字

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `fontd.ready` | 可以畫字了 | `generation`：第幾次載入；變了就要重畫 | `z-fontd` | `z-win` |

**`fsd`**：z-fsd 送的：檔案系統的主圖

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `fsd.clean` | 每個分區都卸載好了，可以關電源 | — | `z-fsd` | `z-power` |

**`gate`**：z-gate 送的：讓別人連進來的那扇門（z-tlsd 跑的），送給要開門的那支

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `gate.ready` | 門開好了 | `port`：哪個埠 | `z-gate` | `z-webd` |
| `gate.closed` | 門關著 | `port`：哪個埠 | `z-gate` | `z-webd` |
| `gate.waiting` | 等網路 | `port`：哪個埠 | `z-gate` | `z-webd` |
| `gate.failed` | 開不了 | `port`：哪個埠<br>`reason`：為什麼 | `z-gate` | `z-webd` |

**`gfx`**：z-gfx 送的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `gfx.want` | z-gfx 要畫 | — | `z-gfx` | `z-screen` |
| `gfx.back` | z-gfx 還回來 | — | `z-gfx` | `z-screen` |

**`handover`**：z-handover 送的：新舊交接，送給同一支服務的兩版

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `handover.freeze` | 停在乾淨的地方，把東西收好 | `round`：第幾次交接；對不上的不理 | `z-handover` | `z-turn` |
| `handover.go` | 東西都在你這裡了，開始做 | `round`：第幾次交接；對不上的不理 | `z-handover` | `z-turn` |

**`ime`**：z-ime 送的：一支輸入法服務。哪一支看是誰送的，不用帶

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `ime.ready` | 可以用了 | `entries`：有幾筆<br>`skipped`：跳過幾行<br>`first`：第一個跳過的在第幾行；沒說就是沒有 | `z-ime` | `z-engine`、`z-import-table` |
| `ime.failed` | 不能用 | `reason`：為什麼<br>`line`：第幾行；沒說就是和行數無關 | `z-ime` | `z-engine`、`z-import-table` |

**`imed`**：z-imed 送的：輸入法的主圖

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `imed.ready` | 可以把按鍵送來了 | — | `z-imed` | `z-win` |

**`import_table`**：z-import-table 送的：匯入一份字碼表（z-imed 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `import_table.query` | 問試用的那支讀好了沒 | — | `z-import-table` | `z-ime` |

**`inputd`**：z-inputd 送的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `inputd.query` | 叫 z-usbd 把插著的再說一次 | — | `z-inputd` | `z-usbd` |
| `inputd.ready` | 鍵盤可以用了，現在給文字的終端機；z-win 要就說一聲 | — | `z-inputd` | `z-win` |

**`link`**：z-link 送的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `link.query` | 問線接上了沒 | — | `z-link` | `z-nicd` |

**`mapping`**：z-mapping 送的：用到才載入的檔案，載得怎樣（z-memd 跑的），送給 z-paging

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `mapping.loaded` | 載好了，可以繼續 | `ticket`：哪一次停住；對不上的不理 | `z-mapping` | `z-paging` |
| `mapping.failed` | 讀不到，照當掉處理 | `ticket`：哪一次停住；對不上的不理<br>`reason`：為什麼 | `z-mapping` | `z-paging` |
| `mapping.released` | 放掉了，記憶體還回來（只給自己的 z-memd，不經過通道） | — | `z-mapping` | `z-memd` |
| `mapping.kept` | 剛好又有人用，留著（只給自己的 z-memd，不經過通道） | — | `z-mapping` | `z-memd` |

**`mem`**：用記憶體的程式問 z-memd 的。好幾支都能問，所以不照送的那支取名

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `mem.query` | 問現在夠不夠。通知可能漏掉，所以自己放掉模型以後每 30 秒問一次 | — | 程式裡 | `z-memd` |

**`memd`**：z-memd 送的：記憶體夠不夠，送給用它的程式

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `memd.ok` | 夠用了 | `free`：剩百分之幾 | `z-memd` | 程式裡 |
| `memd.tight` | 不太夠，請還一些；大的 AI 模型先放 | `free`：剩百分之幾<br>`seconds`：幾秒內還；正在回答的可以先答完 | `z-memd` | 程式裡 |

**`netd`**：z-netd 送的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `netd.up` | 網路通了 | — | `z-netd` | `z-dbgnet`、`z-tlsd` |
| `netd.down` | 網路斷了 | — | `z-netd` | `z-dbgnet`、`z-tlsd` |

**`nicd`**：z-nicd 送的：網路線。哪張卡看是誰送的，不用帶

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `nicd.up` | 線剛接上 | `times`：第幾次接上 | `z-nicd` | `z-link` |
| `nicd.on` | 線本來就接著 | `times`：第幾次接上；變了就是中間斷過 | `z-nicd` | `z-link` |
| `nicd.down` | 線沒接，或在重設 | — | `z-nicd` | `z-link` |
| `nicd.none` | 沒有這張卡，或放棄了 | — | `z-nicd` | `z-link` |

**`paging`**：z-paging 送的：一支程式停在還沒載入的地方（z-init 跑的，以後 z-appd 也跑），送給 z-memd

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `paging.wanted` | 請載這一塊 | `mapping`：哪一個檔案<br>`block`：第幾個 2 MB，從 1 算起<br>`ticket`：哪一次停住；再說一次時用同一個 | `z-paging` | `z-mapping` |

**`power`**：z-power 送的：關機、重開機（z-init 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `power.quit` | 要關機了，請登出；還沒存的先問。每 5 秒說一次 | `round`：第幾次關機 | `z-power` | `z-desk` |
| `power.stay` | 不關機了 | `round`：第幾次關機 | `z-power` | `z-desk` |
| `power.unmount` | 每個分區都卸載，不再開檔 | — | `z-power` | `z-fsd` |

**`question`**：問助手的。桌面（z-desk）和每個 chat 都會問，所以不照送的那支取名；問的字放在共用記憶體

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `question.query` | 問助手在不在、這個對話做到哪裡 | `talk`：哪一個對話；沒說就是要一個新的 | `chat`、`z-prompt` | `z-assistd`、`z-talk` |
| `question.asked` | 問一句。每 5 秒再說一次，直到有回答 | `talk`：哪一個對話；沒說就是要一個新的<br>`question`：第幾題；再說一次用同一個，不會答兩次 | `chat`、`z-prompt`、`z-work` | `z-assistd`、`z-talk` |
| `question.cancel` | 不問了，正在做的也停下來 | `talk`：哪一個對話；沒說就是要一個新的<br>`question`：第幾題 | `chat`、`z-prompt`、`z-work` | `z-talk` |
| `question.close` | 視窗關了，對話存起來 | `talk`：哪一個對話；沒說就是要一個新的 | `chat`、`z-desk` | `z-talk` |

**`report`**：z-report 送的：在桌面報告通知（z-desk 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `report.write` | 請把這則通知寫成人話；5 秒內沒寫好就用原文 | `notice`：哪一則 | `z-report` | `z-assistd` |

**`review`**：z-review 送的：太極看完一件事（z-taiji 跑的）。說可以的，照樣要問你

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `review.passed` | 看不出問題 | `errand`：哪一件<br>`content`：看的是哪一份內容；和現在的不一樣就不算 | `z-review` | `z-errand` |
| `review.refused` | 不行 | `errand`：哪一件<br>`content`：看的是哪一份內容<br>`reason`：哪一條 | `z-review` | `z-errand` |

**`screen`**：z-screen 送的：畫面歸誰畫

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `screen.yours` | 給 z-gfx 畫 | — | `z-screen` | `z-gfx` |
| `screen.none` | 這台沒有螢幕 | — | `z-screen` | `z-gfx` |
| `screen.booted` | 系統開好了，開機畫面可以收了 | — | `z-gfx`、`z-screen` | `z-gfx`、`z-splash` |
| `screen.trouble` | 開機出錯，開機畫面要切到訊息模式 | — | `z-gfx`、`z-screen` | `z-gfx`、`z-splash` |

**`service`**：z-service 送的：一支服務的狀況。service.fault 由 z-taiji 轉給值班的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `service.fault` | 有服務當掉 | `service`：哪一支服務<br>`kind`：為什麼停下來 | `z-service`、`z-taiji` | `z-agent`、`z-fix`、`z-taiji`、`z-target` |
| `service.trap` | 停在停點、中斷點 | `service`：哪一支服務<br>`kind`：為什麼停下來 | 程式裡 | `z-target` |
| `service.held` | 停好了 | `service`：哪一支服務 | `z-service` | `z-target` |
| `service.up` | 在跑了 | `service`：哪一支服務 | `z-service` | `z-target` |
| `service.gone` | 被重啟或收掉 | `service`：哪一支服務 | `z-service` | `z-target` |
| `service.suspect` | 7 天內至少 2 支、共 3 次當在同一個 64 KB：那一段記憶體可能壞了，請 z-memd 測。只有那一段歸 z-memd 時才送 | `address`：那 64 KB 從哪裡開始 | 程式裡 | `z-memcheck` |

**`session`**：z-session 送的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `session.lock` | 鎖定，或換人用 | `terminal`：哪個終端機 | 程式裡 | `z-login` |
| `session.view` | 要看哪一張流程圖。每次都說完整，漏掉一次沒關係 | `service`：哪一支服務<br>`copy`：它的第幾份圖，1 是主圖<br>`top`：從第幾行開始畫；沒說就跟著現在的 state 捲 | `z-session` | `z-chart` |

**`splash`**：z-splash 送的：正常開機畫面

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `splash.query` | 問系統開好了沒 | — | `z-splash` | `z-screen` |

**`taiji`**：z-taiji 送的：誰值班

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `taiji.monitor` | 你值班 | — | `z-taiji` | `z-agent` |
| `taiji.train` | 你去訓練 | — | `z-taiji` | `z-agent` |

**`talk`**：z-talk 送的：一個對話（z-assistd 跑的）。ready、working、answered、failed 送給說話的那一邊，其他送給 z-shell

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `talk.ready` | 可以問 | `talk`：哪一個對話；沒說就是要一個新的 | `z-talk` | `chat`、`z-prompt` |
| `talk.working` | 還在做 | `talk`：哪一個對話；沒說就是要一個新的<br>`question`：第幾題 | `z-talk` | `chat`、`z-prompt`、`z-work` |
| `talk.answered` | 有答案了，內容在共用記憶體 | `talk`：哪一個對話；沒說就是要一個新的<br>`question`：第幾題<br>`kind`：是回答還是反問 | `z-talk` | `chat`、`z-prompt`、`z-work` |
| `talk.failed` | 答不出來 | `talk`：哪一個對話；沒說就是要一個新的<br>`question`：第幾題<br>`reason`：為什麼 | `z-talk` | `chat`、`z-prompt`、`z-work` |
| `talk.errand` | 請做一件事；命令放在共用記憶體。每 5 秒再說一次 | `errand`：哪一件，一直往上加，重啟也不重來；做過的號碼不再做<br>`times`：開口時 z-shell 是第幾次起來；對不上就不做，回「不確定」 | `z-talk` | `z-errand` |
| `talk.withdraw` | 不做了 | `errand`：哪一件 | `z-talk` | `z-errand` |
| `talk.received` | 結果收到了 | `errand`：哪一件 | `z-talk` | `z-errand` |

**`target`**：z-target 送的：除錯時要服務停住、繼續

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `target.hold` | 停著，先別重啟 | `service`：哪一支服務 | `z-target` | `z-service` |
| `target.resume` | 讓它繼續 | `service`：哪一支服務 | `z-target` | `z-service` |
| `target.done` | 現場抄完了 | `service`：哪一支服務 | `z-target` | `z-service` |

**`term`**：終端機。鍵盤、序列埠、登入都會送（z-inputd、z-debugd、z-login），所以不照送的那支取名

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `term.query` | 問終端機能不能用 | — | `z-desk`、`z-login`、`z-session` | `z-dbgnet`、`z-debugd`、`z-inputd`、`z-login`、`z-visit`、`z-webd`、`z-win` |
| `term.ready` | 可以打字 | — | `z-dbgnet`、`z-debugd`、`z-inputd`、`z-login`、`z-visit`、`z-win` | `z-desk`、`z-login`、`z-session`、`z-wire` |
| `term.gone` | 暫時不行 | — | `z-dbgnet`、`z-debugd`、`z-inputd`、`z-login`、`z-visit`、`z-win` | `z-desk`、`z-login`、`z-session`、`z-wire` |
| `term.none` | 這台沒有 | — | `z-dbgnet`、`z-debugd`、`z-inputd`、`z-webd`、`z-win` | `z-login`、`z-session`、`z-wire` |

**`tlsd`**：z-tlsd 送的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `tlsd.query` | 問網路通了沒 | — | `z-tlsd` | `z-netd` |

**`turn`**：z-turn 送的：輪到誰動手（libs/service 跑的），送給 z-init

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `turn.ready` | 新版備好了 | `round`：第幾次交接；對不上的不理 | `z-turn` | `z-handover` |
| `turn.frozen` | 收好、停住了 | `round`：第幾次交接；對不上的不理 | `z-turn` | `z-handover` |
| `turn.working` | 我在做了 | `round`：第幾次交接；對不上的不理 | `z-turn` | `z-handover` |
| `turn.failed` | 接不了，或收不好 | `round`：第幾次交接；對不上的不理<br>`reason`：為什麼 | `z-turn` | `z-handover` |

**`usbblkd`**：z-usbblkd 送的

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `usbblkd.query` | 叫 z-usbd 把插著的再說一次 | — | `z-usbblkd` | `z-usbd` |

**`usbdev`**：z-usbdev 送的：插著什麼。隨身碟送給 z-usbblkd，鍵盤送給 z-inputd

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `usbdev.found` | 插著一個隨身碟或鍵盤 | `port`：哪個孔；重啟後不變<br>`times`：第幾次插上 | `z-usbdev` | `z-keys`、`z-stick` |
| `usbdev.gone` | 拔掉了 | `port`：哪個孔<br>`times`：第幾次插上的那個 | `z-usbdev` | `z-keys`、`z-stick` |

**`webd`**：z-webd 送的：請 z-tlsd 開門、關門

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `webd.open` | 要開門。每 30 秒說一次，每次都說完整；90 秒沒說，門會自己關 | `port`：哪個埠<br>`who`：給誰用；沒說就當成只收區域網路 | `z-webd` | `z-gate` |
| `webd.close` | 關門 | `port`：哪個埠 | `z-webd` | `z-gate` |

**`win`**：z-win 送的：視窗服務

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `win.keys` | 有畫面了，鍵盤和滑鼠給我。每 30 秒說一次；90 秒沒說就還給文字的終端機 | — | `z-win` | `z-inputd` |
| `win.release` | 沒有畫面了，鍵盤還給文字的終端機 | — | `z-win` | `z-inputd` |
| `win.lock` | 請鎖定這個畫面 | — | `z-win` | `z-login` |
| `win.logout` | 在真的畫面按了登出 | — | `z-win` | `z-desk` |
| `win.power` | 在登入畫面按了關機或重開機 | `kind`：關機還是重開機；沒說就不做 | `z-win` | `z-power` |
| `win.focus` | 現在打字的是哪一格。密碼、登入、要你同意都說「沒有」，不讓輸入法知道 | `field`：哪一格，換一格就換一個號碼；不說是哪支程式<br>`method`：用哪一種輸入法；沒說就是英文<br>`kind`：哪一種格子 | `z-win` | `z-imed` |

**`window`**：z-window 送的：一個視窗（z-win 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `window.close` | 請程式關掉這個視窗 | `window`：哪個視窗 | `z-window` | `chat` |
| `window.kill` | 人按了「強制結束」 | `app`：哪一支程式，z-appd 給的編號 | `z-window` | `z-app` |

**`work`**：z-work 送的：一件背景工作（z-pland 跑的）

| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |
|---|---|---|---|---|
| `work.errand` | 請做一步；命令和同意過的是哪一份，放在共用記憶體。每 5 秒再說一次 | `errand`：哪一件，一直往上加，重啟也不重來；做過的號碼不再做<br>`times`：開口時 z-shell 是第幾次起來；對不上就不做，回「不確定」 | `z-work` | `z-errand` |
| `work.withdraw` | 不做了 | `errand`：哪一件 | `z-work` | `z-errand` |
| `work.received` | 結果收到了 | `errand`：哪一件 | `z-work` | `z-errand` |

**代號的意思**

| 代號 | 值 |
|---|---|
| `app.fail_reason` | 0 `FAIL_REASON_UNSPECIFIED`、1 `FAIL_REASON_ABSENT`（沒有這支）、2 `FAIL_REASON_DAMAGED`（檔案和清單對不上）、3 `FAIL_REASON_MEMORY`（記憶體不夠）、4 `FAIL_REASON_FORMAT`（看不懂的程式）、5 `FAIL_REASON_TIMEOUT`（太久沒好）、6 `FAIL_REASON_FAULT`（當掉） |
| `chart.fail_reason` | 0 `FAIL_REASON_UNSPECIFIED`、1 `FAIL_REASON_NO_SCREEN`（這台沒有螢幕）、2 `FAIL_REASON_LOGGING`（畫面正在收日誌） |
| `desk.power_kind` | 0 `POWER_KIND_UNSPECIFIED`、1 `POWER_KIND_OFF`（關機）、2 `POWER_KIND_REBOOT`（重開機） |
| `errand.result_kind` | 0 `RESULT_KIND_UNSPECIFIED`、1 `RESULT_KIND_DONE`（做好了）、2 `RESULT_KIND_FAILED`（做不成）、3 `RESULT_KIND_UNKNOWN`（命令表沒有）、4 `RESULT_KIND_DENIED`（沒有權限）、5 `RESULT_KIND_REVIEW`（太極說不行，或太極不在）、6 `RESULT_KIND_REFUSED`（你不同意，或沒有人按）、7 `RESULT_KIND_STOPPED`（叫停了）、8 `RESULT_KIND_UNSURE`（不知道做了沒，不重做） |
| `gate.fail_reason` | 0 `FAIL_REASON_UNSPECIFIED`、1 `FAIL_REASON_BUSY`（埠有人用）、2 `FAIL_REASON_RANDOM`（沒有亂數）、3 `FAIL_REASON_CLOCK`（不知道時間）、4 `FAIL_REASON_WRITE`（憑證存不起來） |
| `ime.fail_reason` | 0 `FAIL_REASON_UNSPECIFIED`、1 `FAIL_REASON_ABSENT`（沒有這個檔）、2 `FAIL_REASON_FORMAT`（看不懂）、3 `FAIL_REASON_BIG`（太大） |
| `mapping.fail_reason` | 0 `FAIL_REASON_UNSPECIFIED`、1 `FAIL_REASON_GONE`（磁碟拔掉了）、2 `FAIL_REASON_READ`（檔案壞了，讀不出來）、3 `FAIL_REASON_CHANGED`（z-fsd 重啟後，已經不是同一個檔案）、4 `FAIL_REASON_MEMORY`（沒有記憶體可以放） |
| `review.refuse_reason` | 0 `REFUSE_REASON_UNSPECIFIED`、1 `REFUSE_REASON_TRICKED`（像是被網頁或檔案裡的字騙的）、2 `REFUSE_REASON_HARM`（會弄壞東西或害人）、3 `REFUSE_REASON_REASON`（和你說的對不上）、4 `REFUSE_REASON_MODEL`（沒辦法判斷：模型不在，或太久） |
| `service.fault_kind` | 0 `FAULT_KIND_UNSPECIFIED`（不是故障訊息來的，例如卡住）、1 `FAULT_KIND_PAGE`（讀寫到不該碰的地方）、2 `FAULT_KIND_ILLEGAL`（不認得的指令）、3 `FAULT_KIND_BREAK`（停點、中斷點、單步）、4 `FAULT_KIND_ARITH`（除以 0 之類的）、5 `FAULT_KIND_FPU`（用了浮點）、6 `FAULT_KIND_OTHER`（其他） |
| `talk.answer_kind` | 0 `ANSWER_KIND_UNSPECIFIED`、1 `ANSWER_KIND_DONE`（回答）、2 `ANSWER_KIND_ASK`（反問你一句） |
| `talk.fail_reason` | 0 `FAIL_REASON_UNSPECIFIED`、1 `FAIL_REASON_MODEL`（模型不在，或記憶體不夠載入）、2 `FAIL_REASON_FORMAT`（看不懂模型的答案）、3 `FAIL_REASON_TIMEOUT`（太久了）、4 `FAIL_REASON_STEPS`（做了 8 步還沒完） |
| `turn.fail_reason` | 0 `FAIL_REASON_UNSPECIFIED`、1 `FAIL_REASON_FORMAT`（看不懂舊版的格式）、2 `FAIL_REASON_STATE`（新的圖沒有那個 state）、3 `FAIL_REASON_CHECKSUM`（檢查碼不對）、4 `FAIL_REASON_BUSY`（手上的那一筆做不完） |
| `webd.audience` | 0 `AUDIENCE_UNSPECIFIED`、1 `AUDIENCE_LOCAL`（只收區域網路）、2 `AUDIENCE_ANYONE`（外面也收） |
| `win.power_kind` | 0 `POWER_KIND_UNSPECIFIED`、1 `POWER_KIND_OFF`（關機）、2 `POWER_KIND_REBOOT`（重開機） |
| `win.field_kind` | 0 `FIELD_KIND_UNSPECIFIED`（沒有能打字的地方）、1 `FIELD_KIND_TEXT`（一般的字）、2 `FIELD_KIND_NUMBER`（只收數字，不用輸入法） |

## 2. 每張圖都可能收到的

| event | 什麼時候 | 誰送的 |
|---|---|---|
| `done` | 這個 state 的動作做完了 | 自己的函式 |
| `error.*` | 動作失敗，後面是原因 | 自己的函式 |
| `timeout` | 這個 state 設的時間到了；多久看那個 state | 框架 |
| `limit` | 30 秒內重試超過 3 次 | 自己的函式 |
| `peer.up.*`、`peer.down.*` | 有往來的服務起來了、不在了 | 框架，別人假冒不了 |
| `error.communication` | 送不出去：對方來不及收 | 框架 |
| `done.invoke.*`、`error.invoke.*` | 用 `<invoke>` 叫起的結束了、起不來或放棄了 | 框架 |

## 3. 每張圖自己用的 event

只在那張圖或同一支服務裡面用，不跨服務。`done` 和上面兩節列過的不重複。說明照抄圖上的註解。

**`bdm`**

| event | 什麼時候 |
|---|---|
| `host.command` | 有命令 |

**`chat`**

| event | 什麼時候 |
|---|---|
| `question.entered` | 說完一句；改問別的 |
| `key.cancel` | 按了停止 |
| `answer.yes` | 關掉 |
| `answer.no` | 不關了 |

**`kernel`**

| event | 什麼時候 |
|---|---|
| `retry` | 主機送來的：再試一次 |

**`loader`**

| event | 什麼時候 |
|---|---|
| `error.gop` | 沒有畫面也可以繼續，走序列埠 |
| `check.skipped` | 沒有按 M |
| `memory.bad` | 測到壞的；測完，或按任何鍵停下來以後才送 |
| `check.stopped` | 按了任何鍵，不測了；前面測過的都沒問題 |
| `error.mapkey` | 記憶體地圖剛好變了，再試；最多 4 次 |

**`trap`**

| event | 什麼時候 |
|---|---|
| `syscall` | 程式要求做事 |
| `timer` | 時間到了 |
| `irq` | 鍵盤、網卡有事；還有別的線，接著處理（現在只有 RISC-V 會） |
| `fault` | 程式出錯，例如讀空指標 |
| `spurious` | 假中斷：進來了卻沒有事 |
| `fast` | 快的 IPC：直接換到對方，不經排程 |
| `error.kernel` | 出錯的是核心自己 |

**`z-add`**

| event | 什麼時候 |
|---|---|
| `add.none` | 沒有，或第一次開機 |
| `add.preparing` | 裝到一半 |
| `add.removing` | 移除到一半：都移除 |
| `add.trying` | 試用到一半，重新算 30 秒 |
| `cmd.add` | 使用者看過它要的權限，同意了 |
| `cmd.remove` | 使用者要移除一支加入的；使用者不要了 |
| `error.start` | 5 秒內沒有準備好，或建不起來 |

**`z-agent`**

| event | 什麼時候 |
|---|---|
| `fault.pending` | 剛才忙的時候記下來的 |
| `agent.ready` | 有辦法 |
| `agent.unknown` | 沒辦法，記到日誌 |

**`z-app`**

| event | 什麼時候 |
|---|---|
| `rights.wanted` | 有還沒同意過的，或它換過版本要得更多 |
| `quit.wanted` | 要登出了；要登出了，不用問了 |
| `client.ready` | 它說好了 |
| `client.exit` | 一開就自己結束；自己結束了 |
| `client.fault` | 一開就當掉；當掉了，只有它自己停 |
| `quit.cancelled` | 不登出了 |

**`z-appd`**

| event | 什麼時候 |
|---|---|
| `quit.wanted` | 新的一次 |
| `quit.kept` | 剛才那次已經說不關了 |
| `app.ended` | 一支結束了，收掉那一份；一支結束了，數一數還剩幾支 |
| `apps.none` | 一支都不剩 |
| `app.kept` | 有一支的人說不關了，其他還沒結束的都留著 |

**`z-ask`**

| event | 什麼時候 |
|---|---|
| `request.new` | 新的一件 |
| `request.accepted` | 剛才同意過，對方沒聽到 |
| `request.refused` | 剛才不同意，對方沒聽到 |
| `screen.seen` | 有人登入，也看得到 |
| `request.gone` | 要問的那支不在了 |
| `screen.hidden` | 鎖定了，或 z-gfx 當掉 |
| `answer.yes` | 按了同意 |
| `answer.no` | 按了不同意 |
| `key.cancel` | 按了 Esc |
| `request.same` | 一樣 |
| `request.changed` | 中間改過，照新的重問 |

**`z-assistd`**

| event | 什麼時候 |
|---|---|
| `ai.off` | 設定寫關著；使用者把 AI 關掉 |
| `talk.wanted` | 有人來問，這個對話還沒有開：開一份 z-talk，再把話交給它 |
| `talk.closed` | 一個對話收起來了，收掉那一份；一個對話收起來了，數一數還剩幾個 |
| `report.written` | 寫好了 |
| `talks.none` | 都收好了 |
| `ai.on` | 使用者打開了 |

**`z-blkd`**

| event | 什麼時候 |
|---|---|
| `error.absent` | 沒有這種裝置 |
| `device.error` | 裝置說它壞了，或一個請求 5 秒沒做完 |

**`z-chart`**

| event | 什麼時候 |
|---|---|
| `error.layout` | 沒有排好的位置，或圖換過了、位置是舊的 |
| `view.changed` | 要看另一張 |
| `file.changed` | 那支服務換了圖（reload、update、AI 的修正）；那支服務換了圖，再試一次 |

**`z-compose`**

| event | 什麼時候 |
|---|---|
| `focus.none` | 沒有能打字的地方，或是密碼、鎖定 |
| `focus.direct` | 英文，或只要換鍵盤排列的語言 |
| `focus.ime` | 要用輸入法 |
| `focus.changed` | 換了一格；換了一格，或切換輸入法；換了一格；排著的鍵丟掉；換了一格，還有沒打完的；換了一格，還沒選好 |
| `engine.ready` | 可以用了，或本來就在；後來好了 |
| `engine.failed` | 開不起來 |
| `engine.lost` | 輸入法當掉：組到一半的不見，送出去的不受影響；輸入法剛好當掉，沒成字的本來就要丟 |
| `text.started` | 打了第一個注音或字根 |
| `text.choices` | 要選字 |
| `text.finished` | 按了 Enter，或查到只有一個字；選了，可以送出 |
| `text.cleared` | 刪光了，或按了 Esc |
| `text.picked` | 選了，這句還沒完 |
| `key.cancel` | 按了 Esc，不選了 |
| `text.left` | 前半句送出了，後面還在組 |

**`z-courier`**

| event | 什麼時候 |
|---|---|
| `courier.wanted` | 設定裡有網址 |
| `mail.wanted` | 不往外送，只有本機和網頁看得到；又多一則，先排著；有一則很急的 |
| `mail.pending` | 還有排著的 |
| `error.rejected` | 網址不對、憑證不對，或對方不收 |

**`z-dbgnet`**

| event | 什麼時候 |
|---|---|
| `code.ok` | 猜對了，記住對方的位址 |
| `client.gone` | 對方說再見，或 10 分鐘沒有任何封包 |

**`z-debugd`**

| event | 什麼時候 |
|---|---|
| `console.ok` | 有序列埠 |
| `console.none` | 沒有序列埠 |
| `console.lost` | 核心收回序列埠 |

**`z-desk`**

| event | 什麼時候 |
|---|---|
| `folder.changed` | 桌面資料夾有變，重畫有變的 |
| `prompt.chat` | 按了卡片上的「開成對話」：開一個 chat，接著同一個對話 |
| `item.opened` | 按了 Dock 或桌面上的一個 |
| `choice.logout` | 在選單按了登出 |
| `choice.power` | 在選單按了關機或重開機；z-init 會回頭叫我登出 |
| `key.menu` | 按了無極鍵，或按了選單；又按一次 |
| `item.chosen` | 選了一個 |
| `question.entered` | 是一句話，交給 z-prompt（A11b） |
| `key.cancel` | 按了 Esc |
| `choice.cancel` | 按了「不登出了」 |

**`z-devd`**

| event | 什麼時候 |
|---|---|
| `cmd.rescan` | 要求重找 |

**`z-disk`**

| event | 什麼時候 |
|---|---|
| `error.absent` | 讀到一半不在了；讀寫時才發現不在 |

**`z-drain`**

| event | 什麼時候 |
|---|---|
| `drain.none` | 新的一次 |
| `drain.preparing` | 還沒改給新版：移除新版 |
| `drain.switching` | 改到一半，重做一次 |
| `drain.trying` | 試用到一半，重新算 30 秒 |
| `drain.waiting` | 已經在等舊版做完 |
| `drain.returning` | 正要改回舊版 |
| `drain.leaving` | 已經改回舊版，在等新版做完 |
| `drain.cold` | 正要從頭啟動 |
| `new.ready` | 新版準備好了 |
| `new.fault` | 新版當掉；新版剛好當掉，它還沒收過連線；新版當掉或早就不在 |
| `cmd.rollback` | 使用者不換了；使用者不滿意；使用者要換回來 |
| `old.fault` | 舊版剛好當掉：照常重啟，不影響換版；舊版剛好當掉：不重啟了，新的連線反正要給新版；舊版當掉，不重啟，那幾條由用的人重連；舊版當掉；舊版當掉：照常重啟 |
| `say.again` | 5 秒了舊版還沒開始收尾，再說一次；5 秒了新版還沒開始收尾，再說一次 |
| `old.empty` | 一條都不剩 |
| `cmd.now` | 使用者不等了，剩下的切斷；使用者不等了 |
| `new.gave_up` | 新版一直當掉，被放棄了 |
| `old.back` | 舊版聽到這一句，又在收新的連線了 |
| `old.gone` | 舊版之前就不在了 |
| `new.empty` | 一條都不剩 |

**`z-engine`**

| event | 什麼時候 |
|---|---|
| `engine.wanted` | 要用了；又要用，本來就好了；又要用，還是不行 |
| `engine.unused` | 10 分鐘沒有人用 |
| `engine.removed` | 使用者移除了這一種 |

**`z-errand`**

| event | 什麼時候 |
|---|---|
| `errand.look` | 只是查看或打開，直接做 |
| `errand.granted` | 是背景工作，而且在你同意過的那份範圍裡；由 z-init 核對 |
| `errand.change` | 會改東西 |
| `owner.gone` | 交代的那支當掉，還沒做的都不做 |
| `errand.same` | 一樣 |
| `errand.changed` | 檔案變了，影響的不一樣，從頭再問 |
| `job.stopped` | 停好了，寫明做到哪裡 |

**`z-fix`**

| event | 什麼時候 |
|---|---|
| `fix.none` | 沒有，或第一次開機 |
| `fix.switching` | 換圖換到一半，重做一次 |
| `fix.trying` | 試用到一半，重新算 30 秒；不用再重啟那支服務 |
| `fix.undoing` | 退回到一半，重做一次 |

**`z-fontd`**

| event | 什麼時候 |
|---|---|
| `font.next` | 這個壞了，換下一個 |
| `error.absent` | 還讀不到檔案 |
| `file.changed` | 換了字型檔；檔案出現了 |

**`z-fsd`**

| event | 什麼時候 |
|---|---|
| `volume.mounted` | 第一個分區掛上了；又多一個，更新掛載表；寫不進去退回來的，等一下再試；剛好又插上一支 |
| `volume.lost` | 少了一個，數一數還剩幾個；卸載了一個，數一數 |
| `volumes.none` | 一個都不剩 |
| `volumes.clean` | 沒有掛著的了 |

**`z-gate`**

| event | 什麼時候 |
|---|---|
| `gate.retire` | 換版：之後由另一版開門 |
| `error.offline` | 沒有網路，z-netd 不在，或還沒輪到這一版 |
| `scope.changed` | 改了給誰用：不該進來的切斷，重新聽 |
| `netd.lost` | 網路斷了 |
| `lease.expired` | 90 秒沒人說要開 |
| `gate.resume` | 換回來了：說一聲關著，要開的那支會再叫我開 |

**`z-gdb`**

| event | 什麼時候 |
|---|---|
| `gdb.detach` | gdb 離開，服務繼續跑 |
| `gdb.kill` | gdb 說不要了，服務重啟 |
| `target.gone` | 服務被重啟或收掉，告訴 gdb 程式結束了 |
| `target.stopped` | 停住了 |
| `halt.failed` | 停不下來；停不下來，告訴使用者再按一次 |
| `gdb.continue` | 繼續 |
| `gdb.step` | 走一步 |
| `target.running` | 它其實又在跑了 |
| `gdb.escape` | 停著時連按三次 Ctrl+C：gdb 已經不在了 |
| `gdb.interrupt` | 按了 Ctrl+C |

**`z-gfx`**

| event | 什麼時候 |
|---|---|
| `display.found` | 找到顯示卡（之後做） |
| `driver.ready` | 驅動可以用 |
| `driver.lost` | 驅動不能用；驅動當掉，退回基本畫面 |

**`z-handover`**

| event | 什麼時候 |
|---|---|
| `handover.none` | 新的一次 |
| `handover.undoing` | 還沒輪到新版：都還給舊版 |
| `handover.starting` | 已經交給新版，叫它開始或試用中 |
| `handover.returning` | 正要還給舊版 |
| `handover.cold` | 正要從頭啟動 |
| `new.fault` | 新版當掉；新版當掉，狀態不能信 |
| `cmd.rollback` | 使用者不換了；使用者不滿意，反過來交接 |
| `old.fault` | 舊版剛好當掉；舊版當掉 |

**`z-ime`**

| event | 什麼時候 |
|---|---|
| `error.learned` | 學到的詞壞了：留著給人看，從空的開始 |
| `words.changed` | 有新學到的，而且 30 秒沒打字 |
| `file.changed` | 換了詞庫或字碼表；換了一份 |

**`z-imed`**

| event | 什麼時候 |
|---|---|
| `import.wanted` | 要匯入一份 .cin，開一份 z-import-table；一次一份 |
| `import_table.closed` | 匯入完或不要了，收掉那一份 |
| `list.changed` | 多一種、少一種、換順序 |

**`z-import-table`**

| event | 什麼時候 |
|---|---|
| `key.cancel` | 不要了；按了 Esc |
| `answer.yes` | 按了「加入」 |
| `answer.no` | 按了「不要」 |

**`z-init`**

| event | 什麼時候 |
|---|---|
| `role.primary` | 當主的 |
| `role.standby` | 當備援 |
| `reboot.due` | 收日誌的開機：20 秒到了 |
| `retry` | 10 秒到了 |

**`z-inputd`**

| event | 什麼時候 |
|---|---|
| `source.ready` | 有一個可以用了；插上了 |
| `sources.none` | 每一個都沒有，或都壞了；一個都不剩 |
| `source.lost` | 少了一個，數一數還剩幾個 |
| `source.none` | 有一個沒有接東西 |
| `sources.lost` | 都不能用，但有的還在重設 |

**`z-keys`**

| event | 什麼時候 |
|---|---|
| `error.absent` | 沒有這個鍵盤；佇列已經被收走，只是沒聽到；佇列已經被收走 |
| `keys.replaced` | 換了一個，中間沒聽到拔掉；換了一個，可以再試 |
| `device.error` | 鍵盤出錯 |

**`z-link`**

| event | 什麼時候 |
|---|---|
| `link.changed` | 漏聽了，不是同一次 |
| `use.dhcp` | 沒有特別設定 |
| `use.static` | 設定裡寫了固定位址 |
| `dhcp.offer` | 有人回答 |
| `dhcp.ack` | 給了；續到了 |
| `dhcp.nak` | 不給；不給續 |
| `address.taken` | 有人回答，位址重複；用到一半發現有人用同一個 |
| `lease.renew` | 租期過一半 |
| `lease.expired` | 到期了 |

**`z-login`**

| event | 什麼時候 |
|---|---|
| `login.entered` | 打好了 |
| `login.returning` | 瀏覽器帶著還有效的代號，不用再打密碼（P16） |
| `login.auto` | 開發版的序列埠設成不用登入 |
| `error.empty` | 還沒有任何帳號，而且是本機的終端機 |
| `error.denied` | 名稱或密碼不對；不說是哪一個 |
| `key.cancel` | 按了 Ctrl+C |
| `session.up` | 起來了，或本來就在；起來了 |
| `session.ended` | 起來前就被收掉；登出了；被收掉了 |
| `session.down` | 他的 z-shell 當掉，z-init 會重啟 |

**`z-logind`**

| event | 什麼時候 |
|---|---|
| `terminal.ready` | 有一個可以用了 |
| `terminal.lost` | 少了一個，數一數還剩幾個 |
| `terminals.none` | 一個都不剩 |

**`z-mailbox`**

| event | 什麼時候 |
|---|---|
| `host.event` | 送一個事件給服務 |
| `host.stop.set` | 設停點 |
| `host.stop.clear` | 拿掉停點 |
| `host.continue` | 繼續 |
| `host.reload` | 換狀態圖（P3） |
| `host.unknown` | 看不懂 |
| `reload.ok` | 換好了 |
| `reload.failed` | 讀不懂，留著舊的 |

**`z-mapping`**

| event | 什麼時候 |
|---|---|
| `block.pending` | 還有記下來的，或在背景整份載 |
| `block.bad` | 有一塊記憶體壞了，換一塊重載 |
| `file.complete` | 整份都載好了 |
| `mapping.evict` | 記憶體不夠，這個沒有人在用；這個沒有人在用；沒有人在用了 |
| `error.memory` | 沒有空的 2 MB |
| `error.closed` | z-fsd 不認得這個檔了，它重啟過 |
| `memory.freed` | 有人還了，再試 |
| `error.absent` | z-fsd 還沒起來，或磁碟還沒掛好 |
| `block.present` | 有 |
| `block.missing` | 沒有 |
| `file.used` | 又有人用了，留著 |

**`z-memcheck`**

| event | 什麼時候 |
|---|---|
| `test.pending` | 還沒測完 |
| `audit.mismatch` | 帳對不起來，或漏掉了 |
| `block.good` | 這塊沒問題，測下一塊 |
| `memory.wanted` | 有人要記憶體，馬上讓出來 |
| `audit.due` | 一分鐘了，先對帳，等一下再接著測 |
| `test.finished` | 測完了，日誌寫結果 |

**`z-memd`**

| event | 什麼時候 |
|---|---|
| `reclaim.pending` | 剛才忙的時候記下來的 |
| `memory.plenty` | 夠用；這樣就夠了；恢復到 20% 以上 |
| `memory.low` | 少於 15%；還是少於 15%（說過不夠的話是 20%）；有人還了，超過 5% |
| `memory.critical` | 少於 5%；還是少於 5% |

**`z-netd`**

| event | 什麼時候 |
|---|---|
| `address.ready` | 有一張卡拿到位址了；又多一張，重挑優先的 |
| `address.lost` | 少了一張：那張上的連線都斷掉，重挑優先的 |
| `addresses.none` | 一張都不剩 |

**`z-nicd`**

| event | 什麼時候 |
|---|---|
| `error.absent` | 沒有這種裝置 |
| `wire.up` | 線接上了 |
| `device.error` | 裝置出錯；裝置出錯，或送不出去 5 秒 |
| `wire.down` | 線拔掉了 |

**`z-notice`**

| event | 什麼時候 |
|---|---|
| `notice.new` | 新的一件 |
| `notice.waiting` | 在等人決定 |
| `notice.acting` | 決定了，正在做 |
| `notice.watching` | 做完了，在看有沒有再發生 |
| `notice.quiet` | 只記下來的 |
| `level.quiet` | 小事，或已經自己好了 |
| `level.show` | 要讓人知道 |
| `level.urgent` | 很急，也往外送 |
| `alert.again` | 又一次，次數加一；又一次：更新在同一則，不另外通知；還在做，先記下來；又發生了：重新定多急，附上之前怎麼處理的 |
| `alert.worse` | 變嚴重了；變嚴重了：重新定多急，很急的也往外送；變嚴重了，先記下來；做完或做不成再看；更嚴重了 |
| `choice.made` | 登入的管理者選了怎麼做；之後別的終端機再按會說「已經有人在處理」 |
| `choice.ignore` | 選「先不管」 |
| `alert.cleared` | 自己好了：記「沒有回答」，不算同意；已經好了，不做 |
| `alert.standing` | 還沒好 |
| `alert.changed` | 和他看到的不一樣了，要重新看過再按 |
| `job.done` | 做完了 |
| `job.failed` | 做不成，寫上原因 |

**`z-noticed`**

| event | 什麼時候 |
|---|---|
| `error.damaged` | 紀錄壞了：壞的留著給人看，從空的開始；還在出事的下面會再找到 |
| `alert.found` | 新的一件，開一份 z-notice；同一件事就交給原本那份 |
| `notice.closed` | 一件結束了，收掉那一份 |
| `error.write` | 存不進去 |

**`z-plan`**

| event | 什麼時候 |
|---|---|
| `plan.waiting` | 新的，或還在等時間 |
| `plan.ringing` | 響了，你還沒看到；用原本的號碼，不會變成兩則 |
| `plan.paused` | 暫停中 |
| `time.later` | 還沒到 |
| `time.passed` | 已經過了：關機、當掉時錯過的；好幾次的合成一次 |
| `time.none` | 沒有下一次了 |
| `error.clock` | 不知道現在幾點 |
| `clock.changed` | 對好時間了；時鐘被調過，或換了時區 |
| `plan.removed` | 你刪掉了 |
| `plan.due` | 時間到了 |
| `plan.changed` | 你改了時間 |
| `plan.held` | 你先暫停它 |
| `plan.resumed` | 你又打開了，從現在往後算 |
| `plan.remind` | 是提醒；晚了就寫晚多久 |
| `plan.work` | 是排程的工作 |
| `plan.skip` | 是錯過的，而且設定寫「錯過就算了」 |
| `error.write` | 存不進去：工作先不做，等一下再試；提醒照響，不走這條 |
| `plan.seen` | 你看到了 |
| `plan.snoozed` | 「晚半小時再說」：多記一次 |
| `work.started` | 開了，它自己做 |
| `work.busy` | 上一次的還沒做完，這次跳過，記下來 |

**`z-pland`**

| event | 什麼時候 |
|---|---|
| `error.damaged` | 紀錄壞了：壞的留著給人看，讀得懂的照用，跳一則通知說明 |
| `plan.wanted` | 新的提醒或排程：存好才說「記下了」，開一份 z-plan |
| `plan.closed` | 一個結束了，收掉那一份 |
| `work.wanted` | 要做一件工作：同一個排程上次的還沒做完就不再開；不然開一份 z-work |
| `work.closed` | 一件結束了，收掉那一份，換下一件排隊的；一件結束了，收掉那一份 |
| `error.write` | 存不進去 |

**`z-power`**

| event | 什麼時候 |
|---|---|
| `power.none` | 沒有，或第一次開機；還在問人的也算沒有，請他再按一次 |
| `power.stopping` | 停到一半，接著停 |
| `power.unmounting` | 正在卸載，再說一次 |
| `power.parking` | 只剩最後幾支 |
| `cmd.power` | 打了 poweroff 或 reboot |
| `users.none` | 沒有人在用桌面，或都登出了 |
| `cmd.cancel` | 下命令的人按了 Ctrl+C |
| `services.stopped` | 該停的都停了；都停了 |
| `error.absent` | 沒有 z-fsd，或它被放棄了 |

**`z-prompt`**

| event | 什麼時候 |
|---|---|
| `prompt.wanted` | 你先問了；你問了一句，或選了一段東西再問；改問別的；又問一句；接著問 |
| `key.cancel` | 按了 Esc，不問了；按了 Esc |
| `card.closed` | 按了關掉 |
| `choice.chat` | 按了「開成對話」：這個對話交給 chat，桌面換一個新的 |

**`z-report`**

| event | 什麼時候 |
|---|---|
| `screen.hidden` | 鎖定了，或 z-gfx 當掉 |
| `notice.found` | 有一則 |
| `notice.none` | 都報告過了 |
| `notice.changed` | 清單變了；清單變了，可能有更急的 |
| `time.now` | 可以說 |
| `time.later` | 你在忙 |
| `user.free` | 停下來了 |
| `user.busy` | 這時候你又忙起來了，等一下再說；緊急的不送這個 |
| `notice.cleared` | 已經好了，或別的地方處理了 |
| `choice.made` | 選了怎麼處理 |
| `card.closed` | 按了關掉，留在紀錄裡 |
| `card.asked` | 接著問「為什麼」 |
| `notice.worse` | 變嚴重了，或來了更急的 |
| `screen.seen` | 看得到了 |

**`z-review`**

| event | 什麼時候 |
|---|---|
| `plan.fine` | 看不出問題 |
| `plan.bad` | 不行，說是哪一條、怎麼改就可以 |
| `review.changed` | 內容改過，重新想 |

**`z-screen`**

| event | 什麼時候 |
|---|---|
| `screen.free` | 沒有借出去，或借的那支已經不在 |
| `screen.busy` | 借給 z-gfx 了，它還在 |
| `boot.done` | 該起來的服務都起來了 |
| `boot.failed` | 有服務被放棄，或 30 秒還沒好 |
| `screen.stalled` | 字變了，1 秒都沒畫（停在停點不算） |

**`z-service`**

| event | 什麼時候 |
|---|---|
| `table.new` | 第一次開機 |
| `table.running` | 接手，服務正常 |
| `table.suspect` | 接手，紀錄可疑 |
| `table.gave_up` | 之前就放棄了 |
| `table.off` | 沒有啟動過 |
| `cmd.start` | 有人叫它 |
| `deps.ready` | 前面的好了 |
| `cmd.stop` | 不用了 |
| `ready` | 服務說準備好了 |
| `fault` | 當掉了 |
| `target.gone` | z-debugd 當掉，沒有人會叫它繼續 |
| `backup.ready` | 有新備援了 |

**`z-session`**

| event | 什麼時候 |
|---|---|
| `line.ready` | 按了 Enter |
| `line.empty` | 什麼都沒打 |
| `command.risky` | add、remove、update 這種要先問 |
| `answer.yes` | 打了 yes |
| `answer.no` | 打了別的 |
| `key.cancel` | 按了 Ctrl+C；按了 q、Esc 或 Ctrl+C，不看了；按了 Ctrl+C，後面不印了 |
| `job.started` | 要做一陣子 |
| `view.opened` | 命令是 chart：要看流程圖 |
| `job.done` | 做完了；來不及，已經做完了 |
| `job.failed` | 做不成，有原因；停下來了 |
| `view.moved` | 按了方向鍵 |

**`z-shell`**

| event | 什麼時候 |
|---|---|
| `terminal.ready` | 有一個可以用了 |
| `errand.wanted` | 助手要做一件，或叫停一件沒聽過的，開一份 z-errand；不需要終端機；助手要做一件，或叫停一件沒聽過的，開一份 z-errand |
| `errand.closed` | 一件結束了，收掉那一份 |
| `terminal.lost` | 少了一個，數一數還剩幾個 |
| `terminals.none` | 一個都不剩 |

**`z-splash`**

| event | 什麼時候 |
|---|---|
| `mode.normal` | 正常模式 |
| `mode.messages` | 選了訊息模式，或已經開完，或 z-gfx 當掉過 |
| `movie.end` | 播完了 |
| `key.pressed` | 按了任何鍵，跳過 |

**`z-stick`**

| event | 什麼時候 |
|---|---|
| `error.absent` | 佇列已經被收走：拔掉了，只是沒聽到；佇列已經被收走 |
| `say.again` | z-fsd 剛起來 |
| `stick.replaced` | 換了一支，中間沒聽到拔掉 |

**`z-taiji`**

| event | 什麼時候 |
|---|---|
| `pick.yang` | 用陽 |
| `pick.yin` | 用陰 |
| `pick.none` | 都不在 |
| `review.wanted` | 有一件要看，開一份 z-review |
| `review.closed` | 看完了，收掉那一份 |
| `swap` | 要求互換 |

**`z-talk`**

| event | 什麼時候 |
|---|---|
| `errand.pending` | 當掉前有一件交出去了，還不知道結果；用原本的號碼再問，不會做兩次 |
| `talk.unused` | 10 分鐘沒有人用 |
| `ai.off` | 使用者把 AI 關掉；AI 關掉，先記下來 |
| `plan.answer` | 可以回答了 |
| `plan.unclear` | 有兩種意思，反問一句，不猜 |
| `plan.errand` | 要查東西或做事 |
| `question.changed` | 改問別的；又改問別的，先記下來 |
| `question.fresh` | 是新的一題 |
| `question.none` | 沒有要問的了 |
| `answer.kept` | 就是剛才那題，再說一次答案 |
| `answer.none` | 就是剛才那題，答不出來 |
| `talk.over` | 視窗關了，或 AI 關掉了 |

**`z-target`**

| event | 什麼時候 |
|---|---|
| `watch.on` | 有人要看；又多一個人 |
| `watch.off` | 少一個，看還有沒有人 |
| `watchers.none` | 都走了 |
| `cmd.halt` | 要它停；本來就停著，再說一次；沒在跑，停不了 |
| `cmd.continue` | 繼續 |
| `cmd.step` | 走一步 |

**`z-tcp`**

| event | 什麼時候 |
|---|---|
| `dial.out` | 連出去 |
| `dial.in` | 連進來，而且三次握手已經做完；沒做完的不開圖 |
| `cmd.accept` | 收下了 |
| `cmd.close` | 不收；不連了；我們用完了；我們也用完了 |
| `tcp.reset` | 對方切斷 |
| `address.lost` | 這張網路卡沒有位址了；沒有網路了 |
| `tcp.connected` | 連上了 |
| `tcp.finished` | 對方說它送完了 |
| `tcp.closed` | 兩邊都說完再見了 |

**`z-tensor-pool`**

| event | 什麼時候 |
|---|---|
| `reclaim.pending` | 剛才忙的時候記下來的 |

**`z-tls`**

| event | 什麼時候 |
|---|---|
| `dial.out` | 連出去 |
| `dial.in` | 從 z-gate 那扇門進來的（P16） |
| `tcp.connected` | 連上了 |
| `cmd.close` | 不連了；我們用完了 |
| `tls.finished` | 對方好好說了再見，資料是完整的 |

**`z-tlsd`**

| event | 什麼時候 |
|---|---|
| `connection.closed` | 少了一條連線，數一數還剩幾條；少了一條連線；少了一條連線，把剩幾條寫進狀態頁 |

**`z-turn`**

| event | 什麼時候 |
|---|---|
| `turn.mine` | 平常啟動，或當掉重來：從頭開始 |
| `turn.later` | 新版，來接手的 |

**`z-update`**

| event | 什麼時候 |
|---|---|
| `update.none` | 沒有，或第一次開機 |
| `update.swapping` | 換到一半 |
| `update.undoing` | 退回到一半：一律用舊檔 |
| `update.trying` | 試用到一半，重新算 30 秒 |
| `update.handing` | 交接到一半，由 z-handover 接著做 |
| `update.sharing` | 新舊並存、還在試用，由 z-drain 接著做 |
| `cmd.update` | 使用者同意換 |
| `cmd.rollback` | 使用者要退回上一版；使用者不換了；使用者不等了 |
| `update.handover` | 清單寫 handover，而且沒有加 now |
| `update.drain` | 清單寫 drain，而且沒有加 now |
| `drain.settled` | 試用有結果了，或早就結束了 |
| `error.start` | 5 秒內沒有準備好，或建不起來 |

**`z-usbblkd`**

| event | 什麼時候 |
|---|---|
| `stick.ready` | 有一支可以用了；又多一支 |
| `stick.lost` | 少了一支，數一數還剩幾支 |
| `sticks.none` | 一支都不剩 |

**`z-usbd`**

| event | 什麼時候 |
|---|---|
| `error.absent` | 沒有 xHCI |
| `port.change` | 有東西插上或拔掉：看每個孔，多的開、少的收 |
| `device.error` | 控制器出錯 |

**`z-usbdev`**

| event | 什麼時候 |
|---|---|
| `port.gone` | 拔掉了，或控制器在重設 |
| `device.storage` | 隨身碟 |
| `device.keyboard` | 鍵盤 |
| `device.hub` | 集線器 |
| `say.again` | 對方剛起來 |
| `port.change` | 它的孔有變化：多的開、少的收 |

**`z-userd`**

| event | 什麼時候 |
|---|---|
| `error.none` | 資料分區好的，但還沒有任何帳號 |
| `error.absent` | 資料分區還沒掛上 |
| `accounts.changed` | 建了第一個；加人、刪人、改密碼、改身分 |
| `cmd.reload` | 救援時把備份放回來了 |

**`z-visit`**

| event | 什麼時候 |
|---|---|
| `request.ready` | 收到完整的一個 |
| `visit.evicted` | 沒登入的太多，先丟最舊的 |
| `tls.finished` | 對方說再見了 |
| `error.cut` | 斷線了 |
| `upgrade.ready` | 網頁要接終端機 |
| `socket.closed` | 網頁關掉了 |
| `error.format` | 送來看不懂的東西 |
| `visitor.known` | 登入了 |
| `visitor.unknown` | 登出、鎖定了，或 z-logind 重啟過 |

**`z-volume`**

| event | 什麼時候 |
|---|---|
| `volume.found` | 磁碟上有這個分區 |
| `volume.dirty` | 上次沒有卸載就斷電或被拔掉 |
| `volume.gone` | 磁碟不在了 |
| `cmd.umount` | 要求卸載 |
| `error.write` | 寫不進去：從現在起只給讀 |
| `cmd.mount` | 要求掛載；要求再試一次 |

**`z-webd`**

| event | 什麼時候 |
|---|---|
| `web.wanted` | 設定寫要開 |
| `visit.closed` | 少了一條連線，收掉那一份 |
| `visit.arrived` | 有人連進來，開一份 z-visit |

**`z-win`**

| event | 什麼時候 |
|---|---|
| `error.screen` | 這台沒有螢幕，或畫面正在收日誌；螢幕不見了 |
| `window.closed` | 一個視窗結束了，收掉那一份，換下一個到最前面 |
| `focus.moved` | 換了一格、切換輸入法、鎖定或解鎖 |
| `user.known` | 有人登入；登入了 |
| `user.unknown` | 沒有人登入，或 z-logind 不在；登出、鎖定了，或 z-logind 當掉；鎖好了 |
| `choice.power` | 在登入畫面按了關機；有人的程式還開著時 z-init 不准 |
| `key.lock` | 按了鎖定 |
| `user.idle` | 10 分鐘沒有動 |
| `key.secure` | 按了 Ctrl+Alt+Del，程式攔不住 |
| `choice.logout` | 按了登出，由 z-desk 先問要不要存 |
| `key.cancel` | 按了回去 |
| `screen.back` | z-gfx 回來了，整個重畫 |

**`z-window`**

| event | 什麼時候 |
|---|---|
| `client.gone` | 程式結束了 |
| `window.shut` | 按了關閉 |
| `client.stuck` | 5 秒都沒有收東西（停在停點不算）；5 秒都沒有收東西 |
| `picture.bad` | 畫面的大小或格式不對，留著上一張 |
| `window.lowered` | 換別的視窗到最前面 |
| `window.shrunk` | 按了縮小 |
| `window.raised` | 按了它，或從 Dock 選它 |
| `client.answered` | 又動了 |
| `kill.chosen` | 按了強制結束；沒有反應可以再按 |

**`z-wire`**

| event | 什麼時候 |
|---|---|
| `wire.wanted` | 有那個檔 |

**`z-work`**

| event | 什麼時候 |
|---|---|
| `work.new` | 新的 |
| `work.doing` | 有一步交出去了，還不知道結果；用原本的號碼再問，不會做兩次 |
| `work.between` | 上一步做完了，下一步還沒開始；重新排隊 |
| `work.held` | 暫停中；剛才記下「暫停」；剛才按的是暫停 |
| `work.asking` | 正在等你決定 |
| `work.over` | 做完了，還沒報告 |
| `work.pause` | 剛好按了暫停，先記下來，挑下一步時看；你按了暫停 |
| `work.cancel` | 不要了，同上；你不要了；本來要暫停，改成不要了，先記下來 |
| `turn.mine` | 輪到我了 |
| `step.next` | 有一步可以做 |
| `step.judge` | 這一步要靠 AI 判斷 |
| `step.blocked` | 剩下的都要等你決定 |
| `step.none` | 都做完了 |
| `error.write` | 存不進去，先不做，等一下再輪；存不進去，等下面那條再試 |
| `work.dropped` | 剛才記下「不要了」；剛才按的是不要了 |
| `step.done` | 做好了 |
| `step.again` | 做不成，而且確定沒做到；換新的號碼再試，最多 3 次 |
| `step.stuck` | 卡住了：同名、空間不夠、超出範圍、不知道做了沒、試了 3 次；標起來要問你 |
| `answer.go` | 照你說的做；要多給範圍的，由 z-errand 另外問你同意 |
| `answer.skip` | 跳過這一步 |
| `work.resume` | 你按了繼續 |

## 4. 測試用的

| event | 什麼時候 | 帶什麼 |
|---|---|---|
| `echo.ready` | z-echo 好了 | — |
| `echo.reply` | z-echo 回答 | — |
| `number` | z-demo 給一個數字。z-peer 用多一個欄位的定義（services/peer/newer/） | `value`：多少 |
| `number_back` | z-peer 加一還回來 | `value`：多少 |
| `ball` | 圖上直接送的 | — |
| `ball_back` | 還回來 | — |
| `noise` | 一直送到滿 | — |
| `nothing` | z-demo 不收的 | — |
| `done2` | 名稱只是像結果，要收得到 | — |
| `errors` | 同上 | — |
| `hello` | 給用 invoke 叫起來的 z-echo | — |
| `finish` | 叫 z-echo 結束 | — |
