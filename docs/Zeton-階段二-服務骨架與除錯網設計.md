# Zeton 階段二：服務骨架與除錯網設計

> 對應 `Zeton-設計摘要.md` §12.2 路線圖的第 2 階段：z-debugd → z-shell → virtio 磁碟／網路／輸入 → z-tensor-pool，並把現有模組搬出核心。
>
> - 寫於 2026-12-23，**草稿**。基準是 Zeton `b3f420f`（階段一做到 S6）。S7、S8 已在 2026-12-23 做完，和本文有關的差異見階段一 §10.9；S9 還沒做，本文假設它照 `Zeton-階段一-微核心原型設計.md`（以下稱「階段一」）完成；S7 做完後要回來核對 §3。
> - 路徑從 Zeton 版本庫的根目錄算起。標 **〔定〕** 的是這份設計做的決定；標 **〔待確認〕** 的要使用者決定（目前沒有；決定過的在 §14）。
> - R1–R16 是 `Zeton-設計推演-2-Z-OS對話整理.md` 的需求編號。

## 1. 目標與範圍

**做完的樣子**：核心裡不再有任何模組，只剩 IPC、權能、排程、位址空間、中斷。每支服務都是獨立的 ELF，由 z-init 照一份清單啟動。用 gdb 或 SCXML 編輯器可以停住任何一支服務（z-init 除外）。使用者在螢幕或序列埠的 z-shell 上看得到服務、弄壞服務、換狀態圖。系統讀寫得到磁碟和 USB 隨身碟、收得到鍵盤、連得上網路。任何一支驅動當掉，都能重啟而不影響別人。階段三的 AI 層要用的基礎（浮點、TCP／TLS、寫檔、USB）都已經備好（§9.5）。

| 這一階段做 | 這一階段不做（排在哪裡） |
|---|---|
| 服務清單、服務之間的事件通道、服務換版（§4.4） | 執行中加入清單裡沒有的服務（之後）；換版時保留服務內部的資料 |
| z-debugd：主控台、GDB、SCXML 停點、飛行紀錄 | AI 驗屍（階段三）、PMU 計數器（之後） |
| 現有模組搬出核心，`kmod` 改名 `bdm`，只留在開發版跑開機（§6.2） | 換成真正的 AI 模型（階段三） |
| 裝置探測、virtio 磁碟／輸入／網路 | AHCI、NVMe、virtio-gpu；實體網卡只做除錯用的一種（§5.6） |
| 讀 FAT32；資料分區可以寫（§9.5） | 出貨版把更新存進隨身碟（階段五） |
| USB：xHCI、隨身碟、鍵盤（§9.5） | USB 網路卡、攝影機、音效 |
| ARP、IPv4、ICMP、UDP、DHCP、DNS、TCP、TLS（只當用戶端） | IPv6、對外提供服務（之後） |
| 使用者程式的浮點和 SIMD（§9.5） | AVX-512、SVE、RISC-V 向量（之後） |
| z-tensor-pool | z-npud、z-agentd（階段三）、z-actd（階段四） |
| 多核（P9） | 換 z-init、換核心、把新版存進磁碟（階段二之後，見 `Zeton-系統熱更新設計.md`） |
| | IOMMU（§8.4，階段五再評估） |

## 2. 現況：設計要面對的事實

| 事實 | 在哪裡 | 對設計的影響 |
|---|---|---|
| 開機的 6 張圖是 kernel、gfx、net、taiji、yang、yin。後 5 張只有圖，沒有任何 C++ 動作 | `services/`、`ai/` 底下只有 `.scxml` | 要搬出去的是 **5 個**；`kernel.scxml` 留在核心。搬的主要工作是「補上程式」，不是移植 |
| 「故障 → 重新載入 → 超過 3 次放棄」寫在核心的 `supervisor.cpp`，yang／yin 只是跟著換 state | `kernel/core/supervisor.cpp` | 要拆成兩半：重啟歸 z-init，診斷歸太極／陽／陰（§6） |
| `<send target="#gfx">` 直接用名稱找對方，直譯器一張圖最多 64 個 state、佇列 32 | `module_manager.cpp`、`libs/scxml` | 名稱要在建立服務時就解析成通道（§4.2） |
| `GetRegs` 只給 PC、SP、狀態；沒有讀寫全部暫存器、單步的方法 | `include/zeton/abi.h` | GDB 需要，要加核心方法（§10） |
| 沒有方法能問一個 Frame 的實體位址 | 同上 | DMA 需要，要加（§10） |
| trace 紀錄的圖編號是 1 byte；Register 紀錄給的是原文的**實體**位址，模擬器當成一整段連續讀 | `include/zeton/trace.h` | 原文要放在實體連續的頁框（§5.5） |
| 模擬器的 SCXML 中斷點靠「核心同步寫 trace，模擬器當場停 CPU」 | `libs/scxml/README.md` | 搬到使用者空間後改用停點，模擬器要配合改（§5.5） |
| 使用者程式不能用浮點 | `services/init/CMakeLists.txt` | 先補上保存浮點狀態（§9.5）；其他服務照舊只用整數 |
| QEMU 的 ARM、RISC-V 預設只給 ACPI、沒有 DTB；裝置寫在 ACPI 的 AML 裡 | 階段一 §2 | 不寫 AML 直譯器，見 §8.2 |
| 網頁版模擬器：x86 沒有 virtio（是 IDE、NE2000），RISC-V 沒有磁碟、網路、鍵盤；ARM 都有 | `claude/模擬器-硬體比較與共用元件.md` | 驅動在這兩台沒東西可測（§12） |
| vm-native 的 virtio 磁碟、網路用舊版（legacy）介面；輸入、顯示用新版（modern） | 同上、`rvvirtio.c` | 驅動兩種介面都要會（§8.3） |

## 3. 整體做法

```mermaid
flowchart TB
  subgraph APP["使用者看得到的"]
    SH["z-shell"]
    AI["z-taiji／z-yang／z-yin"]
  end
  subgraph SVC["協定與畫面：不能碰硬體"]
    GFX["z-gfx"]
    FS["z-fsd"]
    NET["z-netd"]
    TP["z-tensor-pool"]
  end
  subgraph DRV["驅動：各自只有一個裝置"]
    BLK["z-blkd"]
    IN["z-inputd"]
    NIC["z-nicd"]
  end
  INIT["z-init（主／備）"]
  DBG["z-debugd（擁有序列埠）"]
  DEV["z-devd（只探測）"]
  SH --> GFX
  SH --> FS --> BLK
  NET --> NIC
  IN -. 事件 .-> SH
  INIT -. 啟動、重啟 .-> SVC
  INIT -. 啟動、重啟 .-> DRV
  DEV -. 回報裝置 .-> INIT
  DBG -. 停住、檢查 .-> SVC
```

五條原則：

1. **驅動和協定分成兩支程式〔定〕**。沒有 IOMMU 時，能做 DMA 的程式等於能寫任何記憶體（§8.4）。所以解析外來資料的程式（封包、檔案系統）不能有 DMA 能力：`z-nicd`／`z-netd`、`z-blkd`／`z-fsd` 分開。
2. **資源由 z-init 切，z-devd 只回報〔定〕**。這樣 z-devd 死掉或重啟，已經在跑的驅動不受影響。
3. **事件用通道，請求才用 `Call`**（階段一 §8.6）。`Call` 只能由上往下；z-init 不對任何服務 `Call`，免得被拖住、讓備援以為它死了。
4. **沒有 z-debugd、AI、畫面，系統照樣能開**。它們都是可以缺的。
5. **每一步三個架構都過才進下一步**（R4），和階段一相同。

**優先權**（63 最高）：

| 級 | 誰 | 理由 |
|---|---|---|
| 63／62 | 備援 z-init／主 z-init | 階段一 §10.5 |
| 60 | z-debugd | 服務卡在迴圈裡時也要停得住它 |
| 50 | z-blkd、z-inputd、z-nicd、z-usbd、z-usbblkd | 中斷要儘快處理 |
| 40 | z-fsd、z-netd、z-tlsd、z-tensor-pool、z-devd | |
| 30 | z-gfx、z-shell | |
| 20 | z-taiji、z-yang、z-yin | 診斷可以慢 |

## 4. 服務清單與事件通道

### 4.1 服務清單 `services.xml`〔定〕

- 放在 `\Zeton\services.xml`，和其他開機檔一起載入。用 XML 是因為 `libs/scxml` 已經有解析器。
- z-init 裡內建一份預設的；外部那份讀不懂就退回內建，並在看板上顯示原因（和 SCXML 的規則相同）。
- 階段一 §10.5 說的「服務編號」就是清單裡的順序，權能格照這個編號分配。

```xml
<services version="1">
  <service name="z-debugd" priority="60">
    <need console="1" trace="1" klog="1"/>
  </service>
  <service name="z-blkd" priority="50" after="z-devd">
    <need device="virtio:2" dma="1M"/>      <!-- virtio 裝置種類 2 = 磁碟 -->
  </service>
  <service name="z-fsd" priority="40" after="z-blkd">
    <call to="z-blkd"/>
  </service>
  <service name="z-gfx" priority="30">
    <need framebuffer="1"/>
    <send to="z-taiji"/>
  </service>
</services>
```

- 名稱一律是 `z-` 開頭（階段一 §10.1），`<send target="#z-gfx">` 也用全名。
- 沒寫的就沒有：清單是「誰能拿到什麼、誰能跟誰講話」的唯一來源。z-init 照它建立權能。
- **用到才啟動的服務**寫 `start="invoke"`，開機時不啟動；誰可以用 `<invoke>` 叫它，寫在那一方的 `<invoke to="z-x"/>`（階段一 §8.7）。它要的權能仍寫在自己那一筆，叫它的人不會因此多拿到什麼。
- `after` 只決定順序。等的那支沒起來（例如機器沒有磁碟）時，後面的停在 `waiting`，不算故障。
- 建置時由 `tools/scxml-check` 多檢查一項：圖裡每個 `<send target="#x">` 在清單裡都有對應的 `<send to="x"/>`，而且 `call` 沒有形成圈。

### 4.2 事件通道

`<send>` 的實作：一對服務一個方向，一頁共享記憶體的環形佇列，加上對方的 Notification。

```cpp
struct EventRing {                 // 一頁；只有一個寫的人、一個讀的人
    uint32_t head;                 // 寫的人更新
    uint32_t dropped;              // 寫的人更新：滿了丟掉幾個（讀的人看不到內容，但知道有丟）
    uint8_t  _p0[56];
    uint32_t tail;                 // 讀的人更新
    uint8_t  _p1[60];
    struct Entry {                 // 64 bytes
        uint64_t data;             // 事件附帶的一個數字
        uint32_t seq;
        uint8_t  len, _pad[3];
        char     name[48];         // 事件名稱，最長 47
    } e[32];                       // 2 的次方：索引一直往上加，繞回 0 時才不會錯位
};
```

- 格式和讀寫的程式已經有了（`include/zeton/service_abi.h`），S7 用在 z-init 和每支服務之間。P0 要做的是服務之間直接的通道。

- **一對一條，不共用**。送的人是誰由「哪一條通道」決定，不用相信訊息內容；一支壞掉的服務也塞不滿別人的通道。
- **滿了就丟**，送的人收到 W3C 規定的 `error.communication`。不等待，所以不會互相卡死。
- 讀的人把對方當成不可信：先把整筆抄出來再檢查長度和編號，`head` 不合理就當成通道壞掉，回報 z-init。
- **先取走再處理**：會讓服務當掉的事件，重啟後不會再收到一次。
- 這一頁由 z-init 出，不屬於任何一方，所以服務重啟時通道還在。
- 直譯器收到的事件經 `hooks` 進來，圖不用改。

z-init 自己送的事件：`peer.up`、`peer.down`，附帶對方的服務編號，送給清單裡和它有往來的服務。

### 4.3 留在服務外面的頁〔定〕

服務重啟時它的 Untyped 整塊回收，所以下面幾頁由 z-init 另外出，**服務死了還在**，可以拿來查原因：

| 頁 | 誰寫 | 誰讀 |
|---|---|---|
| 狀態頁（階段一 §10.3） | 服務 | z-init、z-debugd |
| 除錯設定頁 | z-init、z-debugd | 服務 |
| 飛行紀錄（§5.4） | 服務 | z-debugd |
| 事件通道 | 送的一方（`tail` 是收的一方） | 收的一方 |
| SCXML 原文（連續頁框，唯讀） | z-init | 服務、模擬器 |

除錯設定頁改成 z-init 和 z-debugd 都能寫：平常 z-debugd 用；沒有 z-debugd 時 z-init 用。

### 4.4 服務換版〔定〕（R11）

在執行中把一支服務換成新的 ELF。第一版**不保留服務內部的資料**，等於用新檔重啟；別的服務不受影響。換版失敗會自動退回舊檔。

```mermaid
stateDiagram-v2
  [*] --> check
  check --> [*]: 不合格（舊的一直在跑）
  check --> swap: 合格
  swap --> trial: 新版 ready
  swap --> rollback: 5 秒內沒有 ready
  trial --> keep: 撐過 30 秒
  trial --> rollback: 30 秒內故障 3 次
  keep --> [*]
  rollback --> [*]: 用舊檔重啟、看板標「退回」
```

1. **先整份讀進記憶體再停舊的**。所以 z-fsd、z-blkd 自己也能換：換的時候不需要它們。
2. **檢查**（舊的還在跑）：架構、大小、每段的範圍、不能同時可寫又可執行；服務說明裡的名稱要和清單一樣、系統呼叫介面和事件通道的版本要相符；內建的狀態圖要讀得懂。
3. **停舊的、建新的**：走和重啟相同的流程（階段一 §10.5），只是換一份原檔。驅動照 §8.5 先停裝置。往來的服務收到 `peer.down`、`peer.up`，通道照用。
4. **試用**：新版當掉仍照常重啟，次數從 0 算；30 秒內第 3 次就不再試新版，改用舊檔啟動，次數歸零。有人用 GDB 停著看的時間不算。
5. **留著舊檔**，直到下一次換版。使用者可以用 `rollback` 自己退回。

規則：

- **權限不跟著新檔變**。新版拿到的仍是 `services.xml` 給這支服務的權能；需要更多權限的新版，要連同新的清單一起換：z-init 列出多了哪些權限，使用者同意才換，不用重開機。這樣換一支服務不會偷偷多拿權限。
- **服務說明**是 ELF 裡的一個 section `.zeton.service`：名稱、版本、系統呼叫介面版本、通道版本、直譯器介面版本（階段一 §10.7），由 `libs/service` 自動產生。沒有這個 section 就拒絕。
- 新、舊兩份原檔的頁框由 z-init 出，放在服務外面，每支服務有固定的兩格（和「格號不靠表」相同）。主 z-init 在換版途中死掉時，服務表那一筆停在「準備」，備援照「可疑先隔離」處理，重建時**一律用舊檔**。
- z-debugd 收到 `service.replaced` 後改用新檔的 statemap，不然 state 會對錯位置。
- 換上去的只在記憶體裡，**重開機就回到磁碟上的版本**，z-shell 要印出這句話。要永久生效，就把新版存進磁碟（`Zeton-系統熱更新設計.md` §7），一樣不用重開機。
- z-init 不走這條路，另有做法（`Zeton-系統熱更新設計.md` §4）。

## 5. z-debugd

### 5.1 它擁有序列埠〔定〕

同一個序列埠上有核心日誌、服務日誌、z-shell、GDB 四種用途。讓 z-debugd 獨占，由它分配：

- 平常是**文字模式**：輸出日誌，輸入的字送給 z-shell。
- z-shell 下 `gdb <服務>` 後變成 **GDB 模式**：日誌先存著，離開（gdb 的 `detach`）後補印。
- z-debugd 因此是第一支啟動的服務（設計摘要 §3.2），不依賴任何驅動。
- z-debugd 沒起來時，核心和 z-init 照階段一用 `DebugPutc` 直接印。

主控台的中斷線現在由 z-init 拿著（S6）。z-debugd 啟動時 z-init 把那條線和序列埠一起交給它；z-debugd 死了再收回來。

**核心日誌**：核心把日誌也寫進一塊環形緩衝，唯讀交給 z-init，再給 z-debugd。z-debugd 接手序列埠後核心就不再碰它，只有停機（panic）時例外。

### 5.2 服務故障時的流程

```mermaid
sequenceDiagram
  participant S as 服務
  participant K as 核心
  participant I as z-init
  participant D as z-debugd
  S--xK: 例外
  K->>I: 故障 IPC
  I->>I: SaveReply（服務停在原地）
  I->>D: 事件 service.fault（編號）
  D->>D: 抄暫存器、狀態頁、飛行紀錄
  alt 有人在用 GDB 看這支服務
    D->>I: 事件 debug.hold
    Note over D,I: 停著，等 GDB 說繼續
  else 沒有
    D->>I: 事件 debug.done
  end
  I->>S: 重啟（或照 GDB 的指示繼續）
```

- 故障一律**先到 z-init**〔定〕，z-debugd 不在必經的路上。設計摘要 §9 原本寫直接送給 z-debugd；那樣 z-debugd 一死，所有故障都沒人接。
- z-init 等 z-debugd 最多 500 ms，沒回應就照常重啟。
- 停著給人看的服務不計入「30 秒 3 次」。
- 「照 GDB 的指示繼續」就是 S6 做好的三種故障回覆：從原指令重來、從指定位址繼續、不救（階段一 §8.5）。
- 誰有權叫 z-init 繼續執行某支服務：只有 z-debugd 那條通道。

### 5.3 GDB

- 支援的封包：`?`、`g`／`G`、`m`／`M`、`c`、`s`、`Z0`／`z0`、`qSupported`、`qfThreadInfo`、`vCont`、`D`，加上 `monitor state`（印出目前的 state 和正在處理的事件）。
- 一次看一支服務。符號由開發機上的 gdb 自己讀那支服務的 ELF，z-debugd 不解析。

| 需要 | 怎麼做 |
|---|---|
| 停住、繼續 | 服務的 Thread 權能（z-init 給一份） |
| 讀寫暫存器 | 新方法 `ReadRegs`／`WriteRegs`（§10） |
| 讀記憶體 | 向 z-init 要「位址 X 所在的頁」，z-init 給那個 Frame 的**唯讀**權能，z-debugd 映射進來看。要到才給，不用事先搬幾百個 |
| 中斷點 | 把指令換成斷點指令。要可寫的 Frame 權能，**只有開發版的 z-init 會給** |
| 單步 | x86、ARM 用硬體旗標；RISC-V 沒有，由 z-debugd 算出下一條指令、放暫時的斷點 |

- 中斷點需要「服務可以執行、z-debugd 可以寫」同一頁，違反階段一 §5.1「不留可寫又可執行的別名」。這是除錯的必要代價，所以限開發版，出貨版在編譯時拿掉，不是用設定關掉。
- **共用的直譯器裡不能放中斷點**：那幾頁所有服務都在用，放一個會停住全部。要停在某個 state，用階段一 §10.2 的停點。
- z-init 不能用這個方式除錯（停住它會觸發備援接手），用模擬器的除錯中心。

### 5.4 飛行紀錄〔定〕

- 每支服務一個環形緩衝，由 `libs/service` 自動寫：收到與送出的 IPC（label、對象、時間）、收到的事件、進入與離開的 state。約 1,000 筆。
- **不由核心記錄**。快速路徑目前 207–237 條指令，每次 IPC 多寫一筆紀錄會讓它離 200 更遠；IPC 內容核心本來也不看。
- 代價：紀錄是服務自己寫的，失控的程式可能寫壞它。所以和狀態頁一樣只當線索。

### 5.5 接上現有的 SCXML 除錯工具

- z-debugd 擁有 trace 裝置（開發版開機那一段是 `bdm` 在用，§6.2），把各服務的飛行紀錄轉成現在的 trace 格式。圖編號 = 服務編號。模擬器面板、SCXML 編輯器看到的東西和現在一樣。
- 因為是轉送，畫面會比實際慢一點點，**模擬器不能再用「看到 trace 就停 CPU」做中斷點**。改成：命令信箱新增 `SetStop`、`ClearStop`、`Continue` 三個命令 → z-debugd 寫除錯設定頁 → 服務自己停在階段一 §10.2 的五個停點。好處是只停那支服務，其他照跑；在 QEMU 和實機上也能用。
- 原有的 `Reload`、`Event` 命令由 z-debugd 轉給 z-init、對應的服務。
- trace 格式兩個版本庫都有一份，要和 J.A.R.V.I.S 的 `scxml-trace.js`、`rvboard.c`、`scxml-editor` 一起改。

### 5.6 用網路除錯〔定〕

很多 PC 沒有序列埠，§5.1 的四種用途在那種機器上都沒有路可走。分兩段處理：

| 誰在負責 | 什麼時候 | 做法 |
|---|---|---|
| 核心的 `netlog`（只有開發版） | z-debugd 起來以前，以及停機時 | 只送、不收、不用中斷，把日誌用 UDP 廣播到開發機 |
| z-debugd | 服務都起來以後 | 日誌、z-shell、GDB 走 z-nicd／z-netd 的 UDP |

**`netlog`**

- 定位和 early UART 相同：一支很小的輪詢驅動，不算違反「核心不放驅動」。出貨版在編譯時拿掉。
- 一個網路卡系列一支：QEMU 用 e1000e；實機先做使用者那台的（Realtek 8111／8125 或 Intel I219／I225）。
- 只送廣播封包，不用 ARP、DHCP。來源位址固定用 `0.0.0.0`，開發機上收 UDP 就好。
- 預設關閉。隨身碟上有 `\Zeton\netlog` 這個檔案才打開。日誌沒有加密，只能用在自己的區域網路。
- z-nicd 要接手那張網路卡以前，核心先停用它並放掉。
- 它抓不到網路卡準備好以前的錯；那一段靠螢幕和寫進隨身碟的日誌（`docs/實機測試.md`，已完成）。

**z-debugd 走網路**

- UDP 會掉封包，GDB 協定本身有確認和重送，夠用；一個封包放一個 GDB 封包。
- 能改記憶體的連線不能誰都連得上：開機時產生一個 6 位數的配對碼顯示在螢幕上，連線要先送對；一次只接受一個來源位址，錯 5 次就關掉到下次開機。
- z-debugd 因此多一個**可以缺**的相依：z-netd。z-netd 或 z-nicd 正在被除錯時，網路這條路會斷，要改走序列埠；沒有序列埠的機器就不能除錯這兩支。

### 5.7 除錯介面用 `<invoke>` 載入〔定〕

z-debugd 本身只內建序列埠，其他介面各是一支 `start="invoke"` 的服務，要用才載入。順序寫在 z-debugd 的圖上，前一種不能用就換下一種，改順序不用重新編譯：

```xml
<state id="dbc" initial="dbc_wait">
  <invoke id="link" type="zeton:service" src="z-dbcd"/>
  <transition event="error.invoke.link link.down" target="lan"/>
  <state id="dbc_wait"><transition event="link.ready" target="dbc_online"/></state>
  <state id="dbc_online"/>
</state>
<state id="lan"> … 同樣的寫法，src="z-dbgnet"，失敗就到 serial … </state>
<state id="serial"/>
```

- `online` 要放在做 `<invoke>` 的 state **裡面**；放在外面的話，一連上就離開那個 state，介面馬上被卸下。
- 介面服務對 z-debugd 都長一樣：收、送兩條位元組佇列，加上 `link.ready`、`link.down`。新增一種介面只要多一支服務、清單多一筆、圖多一個 state。
- `link.ready` 一直沒來也要能換下一種：由介面服務自己計時，到時間送 `link.down`。
- 走網路的那支叫 `z-dbgnet`，把 §5.6 的 UDP 和配對碼包成同樣的兩條佇列，封包交給平常就在跑的 z-netd。z-debugd 因此不直接接 z-netd。
- **只適用服務起來以後**。`netlog` 編在核心裡；核心停機時的輸出一律是直接的函式呼叫，不經過狀態圖，因為直譯器自己可能就是壞掉的部分。

**可以用的介面**

| 介面 | 決定 |
|---|---|
| 有線網路卡 | 做（§5.6） |
| USB 除錯線（xHCI 的 Debug Capability，DbC） | 給沒有網路孔的機器；要機器支援，也要專用的 USB 3 除錯線。先由 loader 印出有沒有支援，確定要用才做 `z-dbcd` |
| USB 網路卡 | 等有了 xHCI 驅動再說 |
| 無線網路卡 | **不做**：要廠商韌體、掃描、WPA，比整個核心還大 |

## 6. 把模組搬出核心

| 現在 | 之後 |
|---|---|
| `services/gfx/gfx.scxml` | `z-gfx.elf`：擁有 framebuffer（§9.1） |
| `services/net/net.scxml` | `z-netd.elf`：圖保留，`nic.attached` 由 z-nicd 送 |
| `ai/{taiji,yang,yin}/*.scxml` | `z-taiji.elf`、`z-yang.elf`、`z-yin.elf` |
| `supervisor.cpp` | 拆成 z-init（重啟）和 z-yang／z-yin（診斷），見下 |
| `module_manager.cpp` | 刪掉 |
| `kmod`、trace、命令信箱 | `kmod` 改名 `bdm`；都只留在開發版，z-init 載入後失效（§6.2） |
| `kernel.scxml` | **留在核心〔定〕**：只跑開機那一段，進到 `idle` 就不再執行 |

### 6.1 重啟歸 z-init，診斷歸 AI〔定〕

1. 服務故障，z-init **立刻**照規則重啟，不等 AI。這是階段一已有的機制。
2. 同時送 `service.fault` 給 z-taiji，z-taiji 依目前角色轉給值班的 z-yang 或 z-yin。圖裡的 `#_supervisor` 改成 `#z-taiji`。
3. 值班的進入 `diagnosing`，看 z-debugd 抄下來的現場，提出修正：**換一份狀態圖**，或「沒辦法」。
4. 修正交給 z-init。z-init 自己檢查（解析得過、必要的 state 都在），換上去；再故障就退回原本那份，並記住這份不行。

- 本階段的診斷仍是規則：同一個 state 連續故障，就換回內建的圖；已經是內建的，就回 `fix.unknown`。階段三把這一步換成模型，介面不變。
- **AI 不能直接動別的服務**：它只能提案，決定權在 z-init。AI 三支全死，系統只是少了診斷。
- `z-taiji.scxml` 的 `ai.fault`：值班的那支自己故障時，z-init 送給 z-taiji，由另一支接手值班。

### 6.2 `bdm`：只留在開發版，z-init 載入後失效〔定〕（2026-12-23 使用者決定）

**`bdm`**（Boot Debug Monitor，開機除錯）是現在程式裡的 `kmod` 在 P3 之後的樣子和名稱：模組搬走，只剩開機除錯。程式在 P3 改名；在那之前程式裡仍叫 `kmod`，本文說到「現在」時也用 `kmod`。它不是服務，不加 `z-`。

| | 開發版 | 出貨版 |
|---|---|---|
| 開機到 z-init 載入 | `bdm` 跑 `kernel.scxml`，接 trace 和命令信箱：面板即時看得到開機流程，也能停在某個 state | 沒有 `bdm`；核心直接跑完 `kernel.scxml`，沒有 trace 和命令信箱 |
| z-init 載入後 | `bdm` **失效**，不再執行 | — |
| z-init 載入失敗（`degraded`） | `bdm` 繼續有效，可以看停在哪個 state、送事件重試 | 只在螢幕和序列埠印出原因 |

- **失效的時間點**：z-init 回報 `ready`、`kernel.scxml` 進到 `idle` 之後。失效時依序：不再收命令 → 放掉 trace 裝置，由 z-init 收著，等 z-debugd 啟動再交給它 → 執行緒結束，不再排程。
- **失效後不會再活過來**，兩隻 z-init 都死了也一樣（見下面的 `root.lost`）。所以熱更換核心時沒有 `bdm` 的狀態要交接；新核心接手時，它的 `bdm` 一開始就是失效的。
- `bdm` 裡只剩 `kernel.scxml`。5 個模組在兩種版本都搬出去，不留在開發版的 `bdm` 裡，否則兩種版本跑的東西不一樣，測了也不算數。
- 出貨版在編譯時拿掉 `bdm`、trace、命令信箱，不是用設定關掉。
- idle 是另一條只會睡的核心執行緒，兩種版本都有。
- z-debugd 還沒接手 trace 的那一小段，面板暫時沒有更新；服務的飛行紀錄照記，接手後補得回來。
- **實機收日誌後自動重開機**（`docs/實機測試.md`，現在由 `kmod` 計時 20 秒）：改由 z-init 計時，時間到再請核心把日誌收尾、重開機（K8）。核心自己當掉時的自動重開機不變，仍由核心處理。z-init 兩隻都死時走下一項，同樣要先收尾日誌；這種開機在開發版也會重開，不停住。
- `root.lost`（兩隻 z-init 都死）改由核心直接處理，不再推動狀態圖：開發版印出兩隻 z-init 的現場後停住、保留記憶體給模擬器查；出貨版重開機。`degraded` 這個 state 只剩「開機時 z-init 起不來」一種情況。
- 除了只在開機時用到的 `kernel.scxml`，核心不再有模組的可變資料，核心熱更新才有條件做。還留在映像裡、要另外搬的幾項，列在 `Zeton-系統熱更新設計.md` §3。

## 7. z-shell

- 一支普通服務，沒有特別的權能。輸入來自 z-debugd（序列埠）和 z-inputd（鍵盤），輸出到 z-debugd 和 z-gfx。
- 它能做的事全靠 z-init 的一個**管理端點**：z-shell 拿到的權能帶著自己的 badge，z-init 看 badge 決定准不准。

| 指令 | 做什麼 | 需求 |
|---|---|---|
| `ps` | 每支服務的 state、優先權、重啟次數、記憶體 | R5 |
| `state <服務>` | 目前的 state 集合、最近 20 筆飛行紀錄 | R7 |
| `send <服務> <事件>` | 送一個事件 | R13 |
| `kill <服務>` | 製造故障（走正常的故障流程） | R13 |
| `restart <服務>` | 重啟並把次數歸零，用來救回「放棄」的服務 | R9 |
| `reload <服務> [檔案]` | 換狀態圖；檔案從 z-fsd 讀 | R2 |
| `update <服務> <檔案>` | 換成新的 ELF（§4.4）；檔案從 z-fsd 讀 | R11 |
| `rollback <服務>` | 退回換版前的 ELF | R11 |
| `gdb <服務>` | 序列埠切到 GDB 模式 | R3 |
| `mount <分區>`、`umount <分區>` | 掛載、卸載（§9.2） | — |
| `log`、`dev`、`ls`、`cat`、`net` | 日誌、裝置、檔案、網路狀態 | — |

- `kill`、`send`、`gdb` 只有開發版有。`update` 在有簽章檢查以前也只有開發版有。

## 8. 裝置與驅動

### 8.1 z-devd：只探測，不給東西

1. z-init 給 z-devd：ACPI 表或 DTB 的唯讀頁、PCI 設定空間。
2. z-devd 列舉裝置，逐一回報：種類、暫存器位址與大小、中斷、**怎麼讓它停下來**（§8.5）。
3. z-init 對照 `services.xml` 的 `device="…"`，從裝置 Untyped 切出那幾頁，連同 IrqHandler 交給驅動。
4. 列舉完 z-devd 就睡著。它重啟後再回報一次，z-init 發現已經配好的就略過。

解析 ACPI／DTB 這種外來表格的程式因此不在 z-init 裡。但 z-devd 能改 PCI 設定空間，所以它屬於要信任的程式。

### 8.2 去哪裡找裝置〔定〕

| 機器 | 找法 | 中斷 |
|---|---|---|
| x86_64（QEMU、vm-native、實機） | PCI：MCFG 有就用 ECAM，沒有就用 I/O port `CF8`／`CFC` | 優先 MSI-X；沒有才用設定空間的 Interrupt Line，並註明不一定對 |
| ARM64、RISC-V，有 DTB | DTB 列出的 virtio-mmio 和 PCI | DTB 寫明 |
| ARM64、RISC-V，只有 ACPI | **本階段不支援**，照樣開機，只是沒有磁碟、網路、鍵盤 | — |

- 原因：傳統中斷的接線（x86 的 `_PRT`）和 ACPI 機器上的 virtio-mmio 都寫在 AML 裡，要讀就得寫一個 AML 直譯器，規模比整個核心還大。
- 所以 QEMU 測試裝置時，ARM 和 RISC-V 加 `acpi=off`。這兩種設定階段一已經在測。
- x86 沒有 MSI-X 又沒有正確 Interrupt Line 時，驅動退回每 10 ms 輪詢一次，看得到就能用，只是慢。

### 8.3 virtio 共用層 `libs/virtio`

- 傳輸：PCI 和 MMIO 各有舊版、新版，共四種，都要支援（vm-native 的磁碟、網路是舊版）。
- 佇列只做 split ring，不做 packed。功能位元只收看得懂的。
- 中斷照「讀乾淨 → `IrqAck` → 再讀一次」的順序（階段一 §6.3），不然會漏掉中斷。
- 一個驅動程式只有一個裝置。第一件事一定是重設裝置：韌體可能還讓它開著。
- 裝置回報的長度、索引一律檢查範圍；不對就當裝置壞掉。
- x86 以外的實機要處理 DMA 的 cache：DTB 有 `dma-coherent` 才當成一致，否則佇列用不快取的對映。模擬器測不出來，和階段一 §12 的限制相同。

### 8.4 DMA 的安全限制，要寫明白

**沒有 IOMMU 時，能設定 DMA 的驅動可以叫裝置寫任何實體記憶體，包括核心。權能擋不住它。**

所以 z-blkd、z-nicd、z-inputd、z-usbd、z-devd 目前都屬於「要信任的程式」。能做的是把它們縮小（§3 原則 1）。IOMMU（VT-d、SMMU）之後做；在那之前，對外的文件不能宣稱「驅動被入侵也影響不到系統」，只能說「驅動當掉可以重啟」。

### 8.5 重啟驅動：先停裝置，再回收記憶體〔定〕

驅動死了，**裝置還在跑**。網卡會繼續把封包寫進原本的緩衝區；如果 z-init 已經把那塊記憶體給了別人，就會把別人的資料寫壞，而且極難查。所以順序固定：

1. `Suspend` 驅動。
2. z-init 執行 z-devd 當初回報的「停機動作」：一個位址、要寫的值、讀回什麼才算停好（virtio 是把 status 寫 0、讀到 0 為止；PCI 另外關掉 Bus Master）。
3. 確認停好才 `Revoke` 記憶體。
4. 等不到（100 ms）就**不回收**那塊 DMA 記憶體，服務標成「放棄」。漏掉一塊記憶體，比記憶體被改壞好。

停機動作由 z-init 直接做，不經過 z-devd，所以 z-devd 死了也能重啟驅動。主 z-init 死掉時，備援接手也照這個順序（階段一 §10.5 的「隔離」）。

### 8.6 三支驅動

| 驅動 | 對上的介面 | 重啟時 |
|---|---|---|
| z-blkd | `Call`：讀、寫、排空；資料放共享頁。寫入本階段只給測試用 | 還沒回的請求回 `Aborted`；讀可以重送，寫由上層決定 |
| z-inputd | 事件：`key`，附帶按鍵碼和按下／放開 | 送一次「全部放開」，免得有鍵卡住 |
| z-nicd | 收、送各一條封包佇列，共享記憶體 | 掉的封包不補；送 `link.down`、`link.up` 給 z-netd |

- x86 實機另外做 PS/2 鍵盤（R13）：放在 z-inputd，用 IoPort 權能，沒有 DMA。
- 序列埠輸入一直可用，所以沒有鍵盤驅動也能操作。

## 9. 上層服務

### 9.1 z-gfx

- 擁有 framebuffer。提供「文字區塊」：上半部服務看板（z-init 的資料）、下半部 z-shell。
- 沒有視窗、沒有圖形 API；那是之後的事。
- z-init 留著 framebuffer 的權能。z-gfx 一死，z-init 馬上把看板畫回來，等 z-gfx 回來再交出去。
- 圖裡的 `pci.display.found` → 載入驅動這條路保留，virtio-gpu 之後再接。

### 9.2 z-fsd

- 讀 GPT／MBR 和 FAT32，**唯讀**。用途是從 ESP 讀新的狀態圖。
- 資料來自磁碟，一律當成不可信：叢集鏈要防繞圈，所有長度檢查範圍。測試用隨機改壞的映像。
- P5 只有唯讀。寫入（P12，§9.5）和掛載、卸載在後面補上。

**掛載與卸載〔定〕**（2026-12-23 使用者決定；FAT32 讀寫做完後接著做，P12）

- **由 z-fsd 做，不在微核心裡**。核心照舊不懂檔案系統，磁碟內容壞掉最多讓 z-fsd 重啟。
- 每個分區各跑一份 `z-volume.scxml`：

| state | 做什麼 | 去哪裡 |
|---|---|---|
| `absent` | 沒有裝置 | 裝置出現 → `checking` |
| `checking` | 認格式、檢查、清掉上次斷電的半成品 | 好 → `mounted`；認不得或壞了 → `rejected` |
| `mounted` | 可以用 | 要求卸載 → `unmounting`；被拔掉 → `absent` |
| `unmounting` | 不收新的請求，寫完手上的，標成乾淨 | 寫完 → `unmounted`；寫不進去 → 回 `mounted` 並說原因 |
| `unmounted` | 可以安全拔掉 | 要求掛載 → `checking`；被拔掉 → `absent` |
| `rejected` | 不能用，說明原因 | 被拔掉 → `absent` |

- 裝置出現就自己掛載。隨身碟的插拔要等 P13，之前用 virtio 磁碟測。
- 掛載點用固定的名稱：開機分區 `/boot`，資料分區 `/data`，其他依序 `/vol1`、`/vol2`。
- 還有檔案開著時，卸載要等它們關掉；10 秒還沒關就回報是哪支服務在用，不硬卸。
- 沒卸載就拔掉：開著的檔案都回錯誤，還沒寫進去的會不見。已經寫完的檔案不受影響。
- **開機分區也能卸載**：開機檔都已經在記憶體裡，不影響執行，只是不能再從它讀檔或存檔。

**其他格式用 `<invoke>` 增加〔定〕**（2026-12-23 使用者決定）

- z-fsd 只內建 FAT32。其他每種格式各是一支 `start="invoke"` 的服務，例如 `z-fs-ext4`，掛載時才載入，卸載或拔掉就收掉。
- 圖上每種格式多一個 state，`<invoke>` 放在它身上；`checking` 認出格式後進到對應的那個，裡面再走 `mounted`、`unmounting`：

```xml
<state id="ext4" initial="ext4_mounted">
  <invoke id="fs" type="zeton:service" src="z-fs-ext4"/>
  <transition event="error.invoke.fs" target="rejected"/>
  …
</state>
```

- z-fsd 管名稱、權限、誰開了哪個檔案；格式服務只負責看懂那個分區。它只能讀寫**那一個分區**，由 z-blkd／z-usbblkd 看 badge 限制，碰不到別的分區。
- 所以加一種格式要三樣：一支服務、圖上一個 state、`services.xml` 一筆。z-fsd 的程式不用改。
- 格式服務壞掉只影響那個分區，z-init 照常重啟它；已有的格式服務照 §4.4 熱更換。
- 限制：執行中加入**清單裡沒有**的服務還沒排進本階段（§1），所以第一次加入新格式要重開一次機。

### 9.3 z-netd

- ARP、IPv4（不支援分段）、ICMP echo、UDP、DHCP。流程照現有的 `net.scxml`。
- 驗收用途：拿到位址、回應 ping、把日誌用 UDP 送到開發機。

### 9.4 z-tensor-pool

- 設計摘要 §4.1 的描述符定成 64 bytes：

```cpp
struct TensorDesc {
    uint32_t buffer_id, generation;  // 世代不同 = 舊的描述符，拒收
    uint64_t offset, bytes;
    uint64_t timestamp;
    uint8_t  dtype, rank, _pad[2];   // I8、U8、I16、I32、F16、BF16、F32
    uint32_t flags;
    uint32_t shape[4];
    uint64_t _reserved;
};
```

- 池子用 2 MB 頁框，所以實體連續，之後 NPU 可以直接用。pool 只負責配置、收回和建立通道；**傳資料時不經過它**。
- 產生者拿到讀寫對映，使用者拿到唯讀對映。
- **限制**：交出去以後，產生者還改得動內容。每次都改對映太慢，所以規定：要拿來做安全判斷的資料（例如 z-actd 的指令）不走 z-tensor-pool，走 IPC 的暫存器。
- 使用者當掉時，pool 收到 `peer.down`，把它手上的緩衝收回。
- 緩衝的記憶體由 z-init 出，和 pool 自己的分開。pool 重啟時從它的帳本頁（有檢查碼）還原；帳本壞了就整池重來，所有使用者收到 `peer.down`。
- 本階段沒有真的 AI 使用者，用一對測試服務驗證。

### 9.5 AI 層要用的基礎〔定〕（2026-12-23 使用者決定拉回本階段）

| 項目 | AI 層拿來做什麼 |
|---|---|
| 浮點和 SIMD | 在 CPU 上跑模型。現在的使用者程式一用浮點就故障，沒有這項，任何模型都跑不動 |
| TCP、TLS | 連雲端模型、下載模型 |
| 寫檔 | 存情境記憶、訓練結果、下載的模型 |
| USB | 開機媒體只有隨身碟，沒有 USB 驅動，實機開機後就讀不到模型、也存不了東西 |

和 AI 無關、不在本階段的兩項：網頁版 x86 的 virtio（階段三）、出貨版把更新存進隨身碟（階段五）。

**浮點和 SIMD**

- **要用的執行緒才開**：建立者給一頁記憶體存浮點狀態（K9）。沒開的照舊故障（階段一 §9），也不多花時間。
- 範圍：x86 到 AVX2，ARM 是 NEON，RISC-V 是 F、D。x86 用哪些依 CPUID，沒有 AVX2 就退到 SSE2。
- **切走時立刻存，不拖到別人要用時才存**。拖延的做法在部分 Intel CPU 上會洩漏別人的暫存器內容。
- 核心自己不用浮點。快速 IPC 只多一次判斷；雙方都沒開浮點時，指令數不能明顯增加。
- GDB 看浮點暫存器：z-debugd 直接讀那一頁。

**TCP、TLS**

- TCP 放在 z-netd，只做主動連出去，不接受別人連進來。加上 DNS。
- TLS 另外一支 `z-tlsd`：金鑰和解析封包的程式分開，z-netd 被攻破也拿不到金鑰。
- **密碼演算法不自己寫**，用現成的 Mbed TLS〔定〕。只有 z-tlsd 連結它，對外的介面是我們自己的，所以要換函式庫或補安全漏洞時，照 §4.4 熱更換 z-tlsd 就好，不用重開機。換的那一刻進行中的連線會斷，由用的人重連。版本固定、原始碼放進版本庫，並附上授權條款。
- 還缺三樣：亂數（CPU 指令或 virtio-rng；都沒有就拒絕連線，不用假亂數代替）、正確的時間（檢查憑證期限；loader 從 UEFI 讀了放進 BootInfo，欄位要另外加）、信任的憑證清單（放開機檔，可以換）。

**寫檔**

- 隨身碟上另外切一個**資料分區**給 z-fsd 寫；開機分區仍然只准覆寫既有檔案（熱更新 §7.2）。資料分區寫壞了，照樣開得了機。
- 格式用 FAT32（單一檔案最大 4 GB，更大的模型要分檔）。更新檔案都是先寫新檔、確定寫進去、再換名；掛載時清掉上次斷電留下的半成品。
- 每支服務只看得到自己的目錄，由 z-fsd 看 badge 決定。

**USB**

- 分兩支：`z-usbd` 管 xHCI 控制器和列舉裝置，有 DMA；`z-usbblkd` 管隨身碟，沒有 DMA，對上的介面和 z-blkd 相同，所以 z-fsd 不用改。
- **鍵盤要一起做**。很多 PC 用 USB 鍵盤，平常由韌體假裝成 PS/2；z-usbd 一接手控制器，這個假裝就停了，鍵盤會失靈。按鍵送給 z-inputd。
- 接手前先照規定向韌體要回控制權。只支援 xHCI，不做 UHCI、EHCI。
- 隨身碟被拔掉是正常情況：回錯誤、等它插回來，不能當成驅動故障。

## 10. 核心要加的東西

盡量少。每一項都寫明為什麼使用者空間做不到。

| # | 方法 | 給誰 | 為什麼要核心做 |
|---|---|---|---|
| K1 | `Thread.ReadRegs(組)`／`WriteRegs(組, …)`，一次 6 個暫存器 | z-debugd | 暫存器在 TCB 裡 |
| K2 | `Thread.SetStep(開關)`；RISC-V 回 `BadOp` | z-debugd | 要特權旗標 |
| K3 | `Frame.GetPhys` → 實體位址 | 驅動 | DMA 要實體位址 |
| K4 | `Frame.SyncCode`：改過的程式碼要讓 CPU 重新讀 | z-debugd | ARM 要特權設定，RISC-V 多核要通知別顆 |
| K5 | `IrqControl.GetMsi(格)` → 要寫進裝置的位址和值（x86） | z-init | 中斷向量由核心分配 |
| K6 | 核心日誌緩衝的唯讀 Frame，放在 z-init 的固定格 | z-debugd | 日誌在核心裡 |
| K7 | 多核（§11） | — | — |
| K8 | 重開機，要先把日誌收尾；要權能，不能轉送 | z-init | 重開機要特權，日誌在核心裡 |
| K9 | `Thread.BindFpu(Frame)`：開啟浮點，狀態存在這一頁 | 建立執行緒的人 | 切換執行緒時要存取浮點暫存器 |

- 寫暫存器時核心要檢查：PC 在 `kUserTop` 以下，旗標只能改使用者可以改的位元。這是最容易出安全漏洞的地方，主機端測試要用隨機值打。
- 刪掉的：`module_manager`、`supervisor`。`bdm`（原 `kmod`）、trace、命令信箱只留在開發版（§6.2）。`libs/scxml` 還留著跑 `kernel.scxml`。
- S5 的指令數上限測試照舊，這些都不能讓快速路徑變慢。

## 11. 多核〔定〕

階段一把多核排在這裡。放在最後才做（P9），因為模組搬出去以後，核心的共用資料才夠少。

- **一把大鎖**：同時只有一顆 CPU 在核心裡。核心每次進去的時間很短，2–4 顆時夠用；要細分等量到瓶頸再說。
- 執行緒固定在一顆 CPU，由 z-init 指定，核心不自動搬。
- 不同 CPU 之間的 IPC 走一般路徑，對方那顆用核間中斷叫醒。
- 拿掉對映時要通知其他 CPU 清 TLB，等全部回報才算完成（階段一 §5.3 已經留了介面）。
- 事件通道、z-tensor-pool 的佇列從第一天就用正確的 acquire／release 寫法。但 x86 模擬和單核都測不出錯，要在 ARM 多核上壓力測試。
- 叫醒其他核：x86 INIT-SIPI-SIPI、ARM PSCI、RISC-V SBI HSM。RISC-V 只能在 QEMU 測（自家模擬器只有一顆 hart）。

## 12. 測試

| 層 | 做法 | 抓什麼 |
|---|---|---|
| 主機端 | 事件通道、virtio 佇列、FAT32、IP、GDB 封包、`services.xml`：主機 clang＋ASan／UBSan，餵隨機資料 | 解析外來資料的錯 |
| 對手測試 | 通道的另一頭故意亂寫 `head`、長度、索引 | 太相信對方 |
| 故障注入 | 每支服務在每個 state 各殺一次，其他服務的重啟次數必須是 0 | 隔離失敗 |
| 驅動重啟 | 大量收封包時殺 z-nicd 1000 次；回收的記憶體先填樣式，再檢查有沒有被寫過 | §8.5 的順序錯 |
| 服務換版 | 每支服務換成：同一版、一開就當的、永遠不 `ready` 的、截斷的、說明不符的；換版的每一步各殺主 z-init 一次 | 沒有退回、舊檔被回收、牽連別的服務 |
| GDB | 用真的 gdb 跑腳本：停、看變數、單步、繼續、離開 | 協定錯 |
| QEMU | `test-qemu.sh` 加磁碟、網路、鍵盤的情境 | 真的 virtio 實作 |
| 模擬器 | 原有測試＋SCXML 面板、停點、熱重載 | 和 J.A.R.V.I.S 的介面 |

**各平台測得到什麼**：

| | QEMU | vm-native | 網頁版 |
|---|---|---|---|
| x86_64 | 全部 | 全部；要先接上 Zeton 開機與 trace 的部分，另外確認 | 沒有 virtio（階段三再加）；浮點、USB 可以測 |
| ARM64 | 全部（`acpi=off`） | 全部 | 全部 |
| RISC-V | 全部（`acpi=off`） | 全部 | 沒有磁碟、網路、鍵盤；JS 的 virtio-mmio 可以直接接上 |

實機（階段一 §12.1 的那台 x86_64 PC）：沒有 virtio，所以測得到的是 z-debugd、z-gfx、z-shell、PS/2 鍵盤、PCI 列舉，以及那張實體網路卡（§5.6）。

## 13. 實作步驟

| 步 | 內容 | 完成的標準 |
|---|---|---|
| P0 | `services.xml` 其餘的項目、服務之間直接的事件通道（`libs/service`、留在服務外面的頁 S7 已做） | 兩支測試服務用 `<send>` 互傳；殺掉一支，另一支收到 `peer.down`、`peer.up`，通道照用 |
| P1 | z-debugd：序列埠、核心日誌、trace 轉送、K6 | 模擬器面板看得到使用者空間服務的 state；殺掉 z-debugd，系統照常 |
| P2 | GDB、停點命令、K1、K2、K4 | 真的 gdb 能停在 `z-demo` 的某一行並單步；SCXML 編輯器能停在某個 state |
| P3 | 5 個模組搬出去、`kmod` 改成 §6.2 的 `bdm`、重啟與診斷分開、K8 | 核心裡只剩 `kernel.scxml`；開發版的面板即時看得到開機流程，z-init 載入後 `bdm` 不再被排程；出貨版的 kernel.elf 裡找不到 `bdm`、trace、命令信箱；兩種版本都跑同一套測試；收日誌的 USB 映像仍會自己重開並存檔；殺 z-gfx 時 z-init 重啟它、值班的 z-yang 走完診斷流程；三支 AI 全死，系統照常 |
| P4 | z-shell（序列埠） | §7 不需要裝置的指令全部能用 |
| P5 | z-devd、`libs/virtio`、z-blkd、z-fsd、K3、K5；服務換版（§4.4） | `reload z-gfx` 用磁碟上的檔案換圖；讀取中殺 z-blkd，資料仍正確；`update z-gfx` 換成會當的版本，自動退回，別的服務重啟次數是 0 |
| P6 | z-inputd、z-shell 上螢幕 | 不接序列埠也能操作 |
| P7 | z-nicd、z-netd、z-debugd 走網路（§5.6）、介面用 `<invoke>` 選（§5.7）；z-nicd 另外做實機那張網路卡 | 拔掉網路線會自動換回序列埠；DHCP 拿到位址、ping 得到、日誌送得出去；殺 z-nicd 1000 次沒有記憶體被寫壞 |
| P8 | z-tensor-pool | 測試服務連續傳 100 萬筆，內容正確、傳遞時沒有拷貝；殺任一方都收得回緩衝 |
| P9 | 多核 | 四顆 CPU 跑完全部測試；通道壓力測試一小時無錯 |
| P10 | 浮點和 SIMD（§9.5、K9） | 兩條執行緒同時算浮點、互相搶 CPU 一小時，結果和單獨跑相同；沒開的執行緒照舊故障；快速 IPC 指令數沒有明顯增加 |
| P11 | TCP、DNS、TLS（`z-tlsd`） | 用 HTTPS 從真的網站抓 1 GB，雜湊正確；過期、名稱不符、不受信任的憑證都拒絕；隨機丟封包、亂改封包不會當 |
| P12 | FAT32 寫入，做完接著做掛載、卸載（§9.2） | 寫檔時在每個磁區各斷電一次：舊檔或新檔一定完整一份，開機不受影響；卸載後再掛載 1000 次內容不變；寫到一半抽掉磁碟，再接回來能掛載 |
| P13 | USB：`z-usbd`、`z-usbblkd`、USB 鍵盤 | QEMU 和實機都能從隨身碟讀寫、用 USB 鍵盤操作；讀寫中拔掉再插回來能恢復；殺 z-usbd 1000 次沒有記憶體被寫壞 |
| P14 | 驗收、更新文件、量核心行數和指令數 | §1「做完的樣子」逐項有測試 |

順序的理由：

- P3 把模組搬出 `kmod` 時，建議順便把 `KernelRoot`、第一輪頁表、日誌環搬出 kernel 映像（`Zeton-系統熱更新設計.md` §3 的 F1–F6）。之後再搬，要重新檢查的程式更多。
- z-debugd 在最前面，後面每一步出錯都靠它查（和階段一 S2 的理由相同）。
- 搬模組（P3）在驅動之前，驅動就不用在舊的 `kmod` 環境裡寫一次、再搬一次。
- `netlog`（§5.6）不屬於任何一步：它在核心裡、不靠服務，知道實機的網路卡型號就可以先做。
- P10–P13 是 AI 層要用的，**編號不代表先後**：P10 只要 P3 做完就能做，建議排在 P9 前面，多核就不用再改一次切換執行緒的程式；P11 要 P7；P12、P13 要 P5。
- P4 和 P5 沒有互相依賴，可以平行做；P8 只依賴 P0，也可以提早。

## 14. 已決定的範圍（2026-12-23 使用者決定）

| # | 問題 | 決定 | 理由 |
|---|---|---|---|
| 1 | 檔案系統要不要能寫？ | **本階段做**（P12），只限資料分區 | AI 層要存記憶、訓練結果和模型。P5 先做唯讀 |
| 2 | 要不要做 TCP？ | **本階段做**（P11），TLS 一起 | AI 層要連雲端模型。日誌和 GDB 仍用 UDP |
| 3 | 多核放在哪裡？ | **留在本階段的 P9** | 階段三的推論會需要；越晚做，要重新檢查的程式越多 |
| 4 | 網頁版 x86 要不要加 virtio？ | 本階段不加；**排到階段三** | x86 用 QEMU 和 vm-native 測就夠。RISC-V 網頁版接上現有的 virtio 比較便宜，可以先做（J.A.R.V.I.S 那邊的工作） |
| 5 | 浮點、USB 放在哪裡？ | **本階段**（P10、P13） | AI 層都要用（§9.5）。1、2、5 三項先前排在階段三，同一天改回本階段 |
| 6 | 資料分區用什麼格式？ | **FAT32**，先完成它；之後 Zeton 能自己掛載、卸載（§9.2） | 長檔名的專利據查已過期（公開發佈前再正式確認一次）；exFAT 仍有專利，不做。已經會讀，隨身碟插到 Mac、Windows 就能放模型進去 |
| 7 | TLS 用哪個函式庫？ | **Mbed TLS**，只放在 z-tlsd；以後可以熱更換 | C 寫的、能裁剪、支援 TLS 1.3；密碼演算法自己寫更危險 |
| 8 | 其他檔案系統格式怎麼加？ | z-fsd 用 `<invoke>` 載入格式服務（§9.2） | 用到才載入，壞了不牽連別的分區 |

目前沒有待確認的問題。

## 15. 和其他文件不同的地方

以這份為準，設計摘要已經跟著改：

| 原本 | 這裡 |
|---|---|
| 「6 個模組」全部搬出核心 | 搬 5 個；`kernel.scxml` 留著跑開機 |
| 故障直接送 z-debugd | 先到 z-init，再通知 z-debugd（§5.2） |
| 核心提供讀 PMU 的原語 | 延後，本階段沒有使用者 |
| 除錯設定頁只有 z-init 能寫（階段一 §10.3） | z-init 和 z-debugd 都能寫（§4.3） |
| 服務只列了 8 支 | 多了 z-devd、z-blkd、z-fsd、z-inputd、z-nicd、z-gfx、z-shell、z-tlsd、z-usbd、z-usbblkd；z-hald 留給階段三的感測器 |
