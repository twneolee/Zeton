# Zeton 階段二：服務骨架與除錯網設計

> 對應 `Zeton-設計摘要.md` §12.2 路線圖的第 2 階段：z-debugd → z-shell → virtio 磁碟／網路／輸入 → z-tensor-pool，並把現有模組搬出核心。
>
> - 寫於 2026-12-23，設計完成，**P0、P1、P2 已做完**（P2 在 2026-12-25 完整測試 90 種全過），**P3、P3b 也做完了**（2026-12-25，開發版 78 種、出貨版 75 種全過；P3 在 MacBook Air 上 84 項全過）。下一步是 P3c（event 定義檔換成 `.proto`），再來是 P4。本階段要用的圖都已補完（2026-12-25）。階段一已全部做完，和本文有關的差異見 `Zeton-階段一-微核心原型設計.md`（以下稱「階段一」）§10.9。
> - 路徑從 Zeton 版本庫的根目錄算起。標 **〔定〕** 的是這份設計做的決定；標 **〔待確認〕** 的要使用者決定（目前沒有；決定過的在 §14）。
> - R1–R16 是 `Zeton-設計推演-2-Z-OS對話整理.md` 的需求編號。

## 1. 目標與範圍

**做完的樣子**：核心裡不再有任何模組，只剩 IPC、權能、排程、位址空間、中斷。每支服務都是獨立的 ELF，由 z-init 照一份清單啟動。用 gdb 或 SCXML 編輯器可以停住任何一支服務（z-init 除外）。使用者在螢幕或序列埠的 z-shell 上看得到服務、弄壞服務、換狀態圖。系統讀寫得到磁碟和 USB 隨身碟、收得到鍵盤、連得上網路。任何一支驅動當掉，都能重啟而不影響別人。階段三的 AI 層要用的基礎（浮點、TCP／TLS、寫檔、USB）都已經備好（§9.5）。

**前段做完的樣子**（§13.1，2026-12-25 分段）：實機從 USB 開機，不接網路、不接序列埠，用鍵盤在螢幕上的 z-shell 下指令；看得到每支服務的流程圖和現在的 state；讀寫得到隨身碟上的檔案，拔掉再插回來能接著用；執行中可以加入、換掉服務；任何一支驅動當掉都會重啟，不影響別人。先只有一個使用者（管理者）。網路、多核、浮點、換版不中斷、多人登入在後段。

| 這一階段做 | 這一階段不做（排在哪裡） |
|---|---|
| 服務清單、服務之間的事件通道、服務換版（§4.4）、執行中加入新服務（§4.5） | 當掉重啟時保留服務內部的資料 |
| z-debugd：主控台、GDB、SCXML 停點、飛行紀錄 | AI 驗屍（階段三）、PMU 計數器（之後） |
| 現有模組搬出核心；`bdm` 只留在開發版跑開機（§6.2） | 換成真正的 AI 模型（階段三） |
| 裝置探測、virtio 磁碟／輸入／網路 | AHCI、NVMe、virtio-gpu；實體網卡只做除錯用的一種（§5.6） |
| 讀 FAT32；資料分區可以寫（§9.5） | 出貨版把更新存進隨身碟（階段五） |
| USB：xHCI、隨身碟、鍵盤（§9.5） | USB 網路卡、攝影機、音效 |
| ARP、IPv4、ICMP、UDP、DHCP、DNS、TCP、TLS；讓別人連進來（P16） | IPv6（之後） |
| 使用者程式的浮點和 SIMD（§9.5） | AVX-512、SVE、RISC-V 向量（之後） |
| z-tensor-pool | z-npud、z-assistd（階段三）、z-actd（階段四） |
| 多核（P9） | 換 z-init、換核心、把新版存進磁碟（階段二之後，見 `Zeton-系統熱更新設計.md`） |
| KPTI（P15b，§9.6） | KASLR、IOMMU（§8.4）：階段五 |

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
| 40 | z-gfx、z-fsd、z-netd、z-tlsd、z-tensor-pool、z-devd | z-gfx 原本排 30，P3-3 改成 40 |
| 30 | z-shell | |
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
  <service name="z-gfx" priority="40">
    <need screen="1"/>                      <!-- 畫面、文字頁（唯讀）、states.tbl -->
    <send to="z-taiji"/>
  </service>
</services>
```

- 名稱一律是 `z-` 開頭（階段一 §10.1），`<send target="#z-gfx">` 也用全名。
- 沒寫的就沒有：清單是「誰能拿到什麼、誰能跟誰講話」的唯一來源。z-init 照它建立權能。
- **用到才啟動的服務**寫 `start="invoke"`，開機時不啟動；誰可以用 `<invoke>` 叫它，寫在那一方的 `<invoke to="z-x"/>`（階段一 §8.7）。它要的權能仍寫在自己那一筆，叫它的人不會因此多拿到什麼。
- **已經能用的**（2026-12-24）：`name`、`priority`、`start`、`after`、`<invoke>`、`<send>`。`<need>` 目前認得 `console`、`trace`、`klog`（P1）、`screen`（P3-3），各只能給一支；`screen.*` 也只有拿到 `screen` 的那支送的才算數，`<call>` 等第一支提供呼叫的服務。寫了不支援的東西，z-init 會說看不懂並改用內建清單，不會當作沒寫。
- `after` 不能形成圈。
- `after` 只決定順序。等的那支沒起來（例如機器沒有磁碟）時，後面的停在 `waiting`，不算故障。
- 建置時由 `tools/scxml-check` 多檢查一項：圖裡每個 `<send target="#x">` 在清單裡都有對應的 `<send to="x"/>`、每個 `zeton:service` 的 `<invoke>` 也有對應（P0 已做）；之後再加 `call` 沒有形成圈。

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

- 格式和讀寫的程式已經有了（`include/zeton/service_abi.h`），S7 用在 z-init 和每支服務之間。服務之間直接的通道是 P0（2026-12-24 完成）。
- **結果類的名稱只有自己和框架能送**：`peer`、`error`、`done`，和以 `peer.`、`error.`、`done.` 開頭的。別的服務送來的一律丟掉，不然可以假冒「對方死了」或「這一步做完了」。送和收兩邊都檢查，`#_parent`、`#_<id>` 經 z-init 轉送時也一樣。
  - ✅ 送、收、經 z-init 轉送三處都擋。日誌寫 `dropped reserved event done to z-demo`，同一條通道一秒最多一次。`scxml-check` 看到圖上往別的服務送這些名稱也算錯。
  - 開發版的主機命令信箱（SCXML 面板送事件）不受限制，測試要用。
- 往來對象最多 8 個，全部的通道最多 32 條；超過就不收這份清單。

- **一對一條，不共用**。送的人是誰由「哪一條通道」決定，不用相信訊息內容；一支壞掉的服務也塞不滿別人的通道。
- **滿了就丟**，送的人收到 W3C 規定的 `error.communication`。不等待，所以不會互相卡死。
- 讀的人把對方當成不可信：先把整筆抄出來再檢查長度和編號，`head` 不合理就當成通道壞掉：丟掉裡面全部的東西、從現在的位置接著用，並回報 z-init。收的一方不重啟，不然一支壞掉的服務可以一直弄死別人。
- **先取走再處理**：會讓服務當掉的事件，重啟後不會再收到一次。
- 這一頁由 z-init 出，不屬於任何一方，所以服務重啟時通道還在。
- 直譯器收到的事件經 `hooks` 進來，圖不用改。

**event 帶的資料：像 protobuf 一樣先定義，再產生程式〔定〕**（2026-12-25 使用者決定，✅ P3b；上面的 `data` 是改之前的樣子）

定義用 **proto3 的格式**（2026-12-25 使用者決定；原本是自己訂的 `messages.xml`，P3c 換掉），放在 `zeton/msg/`，一個 package 一個檔。建置時由 `tools/messages` 產生 C++，送的和收的用同一份：

```proto
// 磁碟和隨身碟                      ← zeton/msg/disk.proto
syntax = "proto3";
package disk;

import "zeton/options.proto";

// 磁碟好了
message ready {
  uint32 disk = 1 [(zeton.key) = true, (zeton.bits) = 16];  // 第幾顆
  uint32 times = 2;  // 第幾次準備好
}
```

- **`package disk` 裡的 `message ready`，全名就是 event 名稱 `disk.ready`〔定〕**（使用者決定），不用另外寫一次。
- **前綴是送出它的那張圖的 class〔定〕**（使用者決定）：`nicd.up` 是 `z-nicd` 送的，寫在 `nicd.proto`。別張圖用到時，一看就知道從哪裡來。
  - **不加 `z-`**：寫 `disk.query`，不寫 `z-disk.query`。`z-` 只用在服務、執行檔和圖的檔名；class、package、event 都不加，而且 proto 的名稱不能有 `-`。圖名中間的 `-` 寫成 `_`（`tensor_pool`）。
  - **共同名稱只有三個**：`disk`（磁碟驅動不只一種，說的話都一樣）、`term`（鍵盤、序列埠、登入都會送）、`cmd`（好幾支都能下的命令）。照送的那支取名的話，每多一種驅動就要改收的圖。
  - 轉送的不改名：z-taiji 把 `service.fault` 轉給值班的，還是 `service.fault`。
  - `lint.py` 會查，前綴寫錯就不過。
  - C++ 寫 `msg::nicd::up`，不放進 class 裡：state 的函式可能同名（`screen` 有 `none()`，也有 `screen.none`）。
- **一個名稱不能同時是 event 又是 package**：有 `number` 就不能有 `number.back`，`protoc` 會擋。這和「圖上寫 `number` 也會收到 `number.back`」是同一條規則。測試用的 `number.back`、`ball.back` 改叫 `number_back`、`ball_back`。
- **只換定義檔，傳送的格式不變**：內容照舊放在通道裡固定的位置，不用 protobuf 的編碼（原因見下）。
- 官方的 `protoc` 讀得懂同一份檔案，網頁面板、Python 工具、AI 層要用時直接產生。但它編出來的 bytes 和通道裡的不同，要送到 Zeton 外面時得轉一次。
- **proto3 沒有的兩樣**，用它正式支援的自訂選項補，寫在 `zeton/options.proto`：`(zeton.bits)` 是占 8 或 16 位元、`(zeton.key)` 是照這一欄交給哪一份。
- **能用哪些寫法，照系統的規則〔定〕**（2026-12-25 使用者決定）。proto3 本身都支援，是我們自己限制：
  - **event**：只用 `uint32`、`uint64`、`int32`、`int64`、`bool`、`enum`。event 是通知，滿了會丟，又只有固定的 40 bytes，長的內容不放在裡面。
  - **`Call` 的請求和回覆**（P5）：另外可以用 `string`、`repeated`、`optional`，內容放共用記憶體，一次最多一頁。`string`（bytes 數）和 `repeated`（個數）**一定要用 `(zeton.max)` 寫上限**，沒寫就建置失敗；收的一方先檢查長度才讀。
  - 兩邊都不用 `bytes`、`oneof`、`map`，真的需要再談。
- `enum` 的第一個一定是 `…_UNSPECIFIED = 0`；面板印名稱，不印數字。現在用在 `service.fault`、`service.trap` 的 `kind`（`service.proto` 的 `fault_kind`，數字和 `abi.h` 的 `FaultKind` 一樣）。

```cpp
zt::send("z-fsd", msg::disk::ready{.disk = 1, .times = 3});   // 程式裡送
const auto m = zt::get<msg::disk::ready>();                   // 收：m.disk、m.times
void fill(msg::disk::query& m) { m.disk = number_; }          // 圖上的 <send> 帶什麼：class 裡寫一次
```

**通道格式改一次**：`data` 換成最多 40 bytes 的內容，一筆從 64 變 96 bytes；32 筆加開頭共 3,200 bytes，還是一頁。

```cpp
    struct Entry {                 // 96 bytes
        uint32_t seq;
        uint8_t  len, size, op, child; // 名稱多長；內容幾 bytes；做什麼；給哪一個 invoke
        char     name[48];
        uint8_t  body[40];         // 照 .proto 的順序，各欄位照自己的大小對齊
    } e[32];
```

- **加欄位不用全部重新 build**：收的先把整個結構清成 0，再抄 `size` 和自己認得的大小裡比較小的那個。`size` 是到最後一個欄位為止，不是 `sizeof`：結構結尾的空位以後可能放新欄位。舊的收新的，多的略過；新的收舊的，沒有的是 0。所以 **0 一定要代表「沒說」**，編號和次數都從 1 算起。
  - **服務編號也改成從 1 算起〔定〕**（2026-12-25，P3c）：現在 0 是 `z-debugd`，`service=0` 分不出是它還是沒說。event、`z-shell`、面板看到的都是同一個號碼。
- **只能在最後面加**：已經有的欄位，編號、型別、順序不能改，也不能刪。`tools/messages` 拿上一次的 `messages.lock`（進 git）比對，改到舊的就讓建置失敗。真的要改就取新的 event 名稱。event 從定義檔拿掉可以，lock 會留著那一行，以後同名的還是要相容。加欄位不改通道版本號。
- **圖上的 `<send>`**：event 有欄位時，那張圖的 class 一定要有 `fill()`，沒寫就建置失敗。轉送也寫在 `fill()` 裡，抄 `zt::get()` 的內容。原本「自動帶正在處理的 event 的數字」和 `zt::with()` 都拿掉，一張圖跑好幾份時才不會帶到別份的號碼。
- **`(zeton.key)`**：同一張圖跑好幾份時，框架看這一欄，交給號碼相同的那幾份；一份都沒有才給主圖。
- **一樣當成不可信**：`size` 超過 40 就丟掉；數字的範圍由收的函式檢查。
- 沒列在 `zeton/msg/` 的 event 不能跨服務送，`scxml-check` 和 `lint.py` 都會查。同一支服務裡面的（送給主圖的）不用列。
- 面板和 z-shell 照同一份定義印出 `disk.ready（disk=1, times=3）`。飛行紀錄和 trace 也記內容，條件中斷點可以寫 `_event.data.disk === 1`。
- **`Call` 的請求和回覆也用同一套**，用 proto3 的 `service`／`rpc` 寫，P5 有第一支提供呼叫的服務時再加。封包、畫面、張量不用，照舊走共用記憶體。

✅ 產生程式、通道改格式、`fill()`、面板印內容都做好了（P3b，2026-12-25，`45e994c`），用的還是 `messages.xml`；換成 `.proto` 是 P3c。

**為什麼不直接用 protobuf 的函式庫和編碼**：不是因為慢。四個欄位編碼加解碼約 43 ns，固定位置寫加讀約 8 ns（2.3 GHz 雲端機器，自己寫的簡化版），和處理一個 event 的整趟約 5,000 條指令比都很小。原因是官方函式庫要動態配置記憶體，也比整個 `libs/service` 大得多；而且長度不固定的格式，要多寫一段解析不可信資料的程式。

**動作的結果走內部佇列〔定〕**（2026-12-25 使用者決定，✅ `01ed159`）：state 的動作做完送的 `done`、`error.*` 和其他結果，放進自己那張圖的內部佇列。

- 為什麼：現在它們和外面來的 event 排同一條。前面先排了一個現在的 state 不收的 event，那個 event 就被丟掉；先處理結果、走到下一個 state，就有機會收到。
- 做法：直譯器的函式表**尾端**加一個 `raise`（只在尾端加，算相容）。z-init 的兩張圖和 `libs/service` 裡，動作執行中送的結果改用它。
- 動作結束以後才發生的事（中斷、時間到、別人回覆）照舊走外部。
- 核心和 loader 不用改：它們一次只送一個結果，處理完才送下一個，前面不會有別的在排。
- 圖不用改。內部的 event 會一直處理到沒有為止，所以圖上只靠結果就能繞的圈一定要有次數上限，不然外面的 event 永遠輪不到。現有的一個是 `z-service` 的 `starting`（`error.*`）→ `stopping`（`done`）→ `starting`，由 `limit` 擋住。

**服務結束後，先清它和 z-init 之間的通道，再告訴別人〔定〕**（2026-12-25，P3）：兩個方向都清。順序是收回記憶體 → 清兩個方向的通道 → 寫 `peer.down` → 才啟動新的一代。

- 為什麼：舊的一代留下的 event 會被當成新的一代送的。例如殘留的 `gfx.want` 讓 z-init 把畫面交給還沒準備好的 z-gfx；殘留的 `screen.yours` 讓新的 z-gfx 以為輪到它畫，兩邊同時畫。
- 除錯用的命令先前已經這樣做（§5.2），現在 z-init 的每條通道都照做。
- ✅ 已做（P3-2，2026-12-25，`e91c782`）：驗收時在兩條通道裡放上一代的 event，重啟後誰都沒有收到。

**`<send>` 的對象**，P3 新增四個（✅ `scxml-check` 都認得；`#z-init` 只收 `gfx.*`、`agent.*`）：

| 對象 | 誰能用 | 送到哪裡 |
|---|---|---|
| `#z-init` | 一般服務 | z-init 裡收這個 event 的那張圖：`gfx.*` 給 z-screen、`agent.*` 給 z-fix |
| `#_service` | z-screen、z-fix | 某一支服務的 `z-service`：z-screen 指 z-gfx 那份，z-fix 指正在試的那支 |
| `#_fix` | z-service | z-fix，但只在它正在試**這支**服務時才送到，其他時候不送，也不算錯 |
| `#_asker` | z-fix | 送這次提案的那支 AI |
| `#_terminal` | z-debugd、z-inputd（P4） | 接終端機的那支：P4 是 z-shell，P15 起是 z-logind，寫在 `services.xml` |
| `#_session` | z-login（P15） | 登入的那個人的 z-shell |

**對方在不在**：清單裡有往來的服務會收到 `peer.up.<名稱>`、`peer.down.<名稱>`（圖上寫 `peer.down` 就全部都收）。做法（2026-12-24 定案，P0）：

- z-init 不送事件，只在對方的除錯設定頁寫「第幾代、在不在」，再叫醒它；框架比較上次看到的，有變才產生事件。佇列滿了也不會漏；z-init 半路死掉，接手的那隻整份重寫一次就好。
- 中間變了好幾次只看得到最後的結果，但換過一代一定先 `down` 再 `up`。
- 停在停點（`held`）算還在。
- 剛起來的服務會先收到目前在的那些 `peer.up.*`。
- 服務自己的 Notification 不再從它的記憶體切，重啟時不換。所以往來對象手上叫醒它的權能一直有效，不用重發。

程式裡用 `zt::send(服務, 事件, 數字)`，收的一方用 `zt::from()`、`zt::data()`。`from()` 由「哪一條通道」決定，送的人假冒不了。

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

在執行中把一支服務換成新的 ELF。換版失敗會自動退回舊檔，別的服務不受影響。有三種換法，寫在清單的 `replace`：

| `replace` | 做法 | 給誰用 |
|---|---|---|
| （沒寫） | 先停再換，不保留服務內部的資料 | 重啟也沒關係的，例如 z-shell、z-devd |
| `drain` | 新舊並存，舊的沒人用了才移除 | 有連線、沒有獨占東西的：z-tlsd |
| `handover` | 新舊並存，用共用記憶體把狀態交給新版 | 有獨占東西的：驅動、z-netd、z-gfx、z-fsd |

先說第一種，其他兩種在後面。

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

**新舊並存的換版〔定〕**（2026-12-23 使用者決定）

上面的做法會先停舊的，手上的連線就斷了。有長時間連線的服務改用這種：新舊同時跑，新的連線給新版，舊版把手上的做完，沒有人用了才移除。清單裡寫 `replace="drain"`，沒寫就是先停再換。

```mermaid
stateDiagram-v2
  [*] --> check
  check --> [*]: 不合格（舊的一直在跑）
  check --> both: 合格，另外啟動新版
  both --> back: 新版沒有 ready，或 30 秒內故障 3 次
  both --> drain: 新版 ready，新的連線改給它
  drain --> back: 試用沒過
  drain --> [*]: 舊版沒有人用，移除
  back --> [*]: 移除新版，新的連線改回舊版
```

- **使用者那一方不用改**。它拿的是服務的「入口」端點，由 z-init 出，不屬於任何一版。換版時改由新版接收；舊版只收已經建立的連線（每條連線有自己的端點）。
- **怎麼知道沒人用了**：服務在狀態頁寫出目前有幾條連線，歸零而且試用期過了，z-init 才移除舊版。用的人當掉時，服務收到 `peer.down`，把它的連線算成結束。
- **最多兩版並存**。舊版還沒移除，就不接受下一次換版。
- **舊版在收尾時當掉就不重啟**，那幾條連線斷掉，由用的人重連。
- **補安全漏洞時不能無限等**：舊版還在，漏洞就還在。`update <服務> <檔案> now` 會在新版 ready 後立刻移除舊版，連線會斷。沒加 `now` 就一直等，看板寫出舊版還剩幾條連線。
- 權能格和原檔都要預留兩份，服務表多記一個「哪一版在接新的連線」。主 z-init 在途中死掉，備援照表接著做；停在「準備」的那一步就移除新版。
- **只適用沒有獨占東西的服務**。有獨占東西的用下面的「交接」。`scxml-check` 看到設定不合要報錯。
- 目前用它的是 z-tlsd，之後的 z-assistd 等再逐支決定。

**有獨占東西的服務：用共用記憶體交接〔定〕**（2026-12-23 使用者決定，P7b）

一個裝置、一個 IP、一個分區，同一刻只能有一支在操作。但兩版可以**同時存在**：舊版還在做事時，新版先載入、準備好、看著同一份狀態，最後只交接「誰能動手」。清單裡寫 `replace="handover"`。

1. **狀態放在服務外面**的「交接區」：由 z-init 出的共用記憶體，服務死了也還在（和 §4.3 那幾頁一樣）。服務平常就直接用那裡的資料，換版時不用另外匯出。
2. 新版啟動，交接區**唯讀**對映進去。它檢查格式版本和內容，準備好後回報 `ready`。這時舊版照常工作。
3. 舊版收到 `handover`：做完手上的一筆，停在乾淨的地方，寫下檢查碼，回報 `done`。
4. z-init 先拿掉舊版的寫入權、裝置暫存器、中斷，**再**交給新版。順序由權能保證，兩版不可能同時動手，不靠程式自律。
5. 新版接著做。期間進來的請求在端點和佇列裡等，不會不見。

目標是停頓在 10 ms 以內，要量過才算數。

| 服務 | 交接區放什麼 | 換版時 |
|---|---|---|
| z-nicd、z-blkd、z-usbd | 裝置佇列（本來就在 DMA 記憶體）和目前的位置 | **不重設裝置**，新版接著同一條佇列做 |
| z-netd | IP、路由、每條 TCP 連線的序號和緩衝區 | 連線不斷，一張網路卡就可以 |
| z-gfx | 畫面上的文字內容 | 畫面不閃 |
| z-fsd、格式服務 | 開著的檔案；還沒寫的先寫完 | 開著的檔案繼續用，不用卸載 |
| z-tensor-pool | 帳本頁（§9.4 本來就有） | 緩衝不收回 |

- **只在正常換版時用，當掉時不用**。當掉的那支可能已經把狀態寫壞，讓新的接著用，會跟著壞。當掉照舊從頭來（驅動照 §8.5 先停裝置）。
- **交接區裡不放指標**，只放編號和相對位置，因為兩版的位址不同。有格式版本和檢查碼。
- 新版要讀得懂舊格式。讀不懂就拒絕交接，並說明只能先停再換、會斷什麼；由使用者決定要不要換。
- **退回舊版**：舊版留著不動，試用 30 秒；這段時間新版用舊格式寫。新版沒當、只是不滿意，就反過來交接回去，一樣不斷。新版當掉，狀態不能信，用舊檔從頭啟動，這時連線會斷。
- 試用期舊版還占著記憶體，但沒有任何寫入權，也收不到中斷。
- 交接區裝得下全部狀態是寫服務的人要負責的，漏放的東西換版後就不見。所以每支用它的服務，都要做「換成同一版 1000 次」的測試。

### 4.5 執行中加入新服務〔定〕（2026-12-23 使用者決定排進本階段，P5b）

`add <檔案>` 加入清單裡沒有的服務，不用重開機。

1. **新服務自己帶一筆清單**，放在 ELF 的服務說明旁邊，寫法和 `services.xml` 的 `<service>` 相同：要哪些裝置、記憶體，和誰講話。那只是**申請**，不是給它的權限。
2. **檢查**：§4.4 的全部項目，加上名稱沒有人用、裝置沒有人用、`call` 不會形成圈、優先權在 z-debugd 以下。
3. **列出它要的權限，使用者同意才給**。如果要讓現有的服務能找它（例如讓 z-fsd 可以 `<invoke>` 它），那也是給現有服務新的權限，一起列出來。
4. **啟動並試用**，規則和換版相同：30 秒內故障 3 次就移除，恢復成沒加過的樣子，別的服務不受影響。

- **位置先留好**：z-init 開機時就保留最多 64 支服務的編號和權能格，加入時挑空的。滿了就拒絕。
  - 現在程式的上限是 16 支服務、32 條通道、每支 8 個往來對象（P0）。本階段自己的服務加上測試服務、每張網路卡一份驅動，會超過 16 支（P3 已經有 9 支，其中 4 支測試用），所以**最晚在 P5 以前要放大**；通道的數量也要跟著重算。
- 現有服務多出來的權能，放在它預留的格子，再送 `cap.added` 事件告訴它。
- 主 z-init 在途中死掉：停在「準備」的那一筆，備援直接移除，不猜使用者原本同不同意。
- **`remove <服務>` 移除後來加入的服務**。還有別的服務在用它，就先列出是誰，確認後才移除。開機清單裡的服務不能移除，只能停掉。
- **重開機後就不見了**，除非把新的清單和檔案一起存進開機媒體（`Zeton-系統熱更新設計.md` §7）。z-shell 要印出這句話。
- 有簽章檢查以前，只有開發版能用（和 `update` 相同）。AI 服務不能叫 z-init 加服務，只能提案。

**例子：加一種檔案格式**。`add z-fs-ext4.elf`，同意「讓 z-fsd 可以叫它、可以讀寫磁碟分區」，再換上多一個 state 的 `z-volume.scxml`。之後掛載的分區用新圖；已經掛載的繼續用舊圖，不會被卸載。

## 5. z-debugd

### 5.1 它擁有序列埠〔定〕

同一個序列埠上有核心日誌、服務日誌、z-shell、GDB 四種用途。讓 z-debugd 獨占，由它分配：

- 平常是**文字模式**：輸出日誌，輸入的字送給 z-shell。z-shell（P4）做好以前，z-debugd 自己只認得一個命令 `gdb <服務>`。做好以後由 z-shell 處理，但 z-shell 沒在跑時 z-debugd 仍認得這一個，不然 z-shell 壞了就不能除錯。
- z-shell 下 `gdb <服務>` 後變成 **GDB 模式**：日誌先存著，離開（gdb 的 `detach`）後補印。
  - **存著的時候不能算卡住**。現在的規則是「有字等著又沒往前印」就重啟 z-debugd，落後半個環核心就自己印，兩個都會弄壞 GDB 連線。所以控制頁的 `taken` 多一個值 2：有人負責，但先不印。核心只有停機時才蓋過去；z-init 改看它的心跳。
  - 環滿了就蓋掉最舊的，補印時說漏了幾個字。
  - gdb 自己當掉、沒有說再見：停著時連按三次 Ctrl+C 就回到文字模式。
- z-debugd 因此是第一支啟動的服務（設計摘要 §3.2），不依賴任何驅動。
- z-debugd 沒起來時，核心和 z-init 照階段一用 `DebugPutc` 直接印。

主控台的中斷線現在由 z-init 拿著（S6）。z-debugd 啟動時 z-init 把那條線和序列埠一起交給它；z-debugd 死了再收回來。

**核心日誌**：核心把日誌也寫進一塊環形緩衝，唯讀交給 z-init，再給 z-debugd。z-debugd 接手序列埠後核心就不再碰它，只有停機（panic）時例外。

**已做**（P1，2026-12-24），實作時的決定：

- 日誌環 32 KB，前面一頁是控制頁：核心寫到第幾個字、印到第幾個、有沒有人負責印。誰在印誰更新「印到第幾個」，所以換手時不會漏、不會重印。
- 三種情況核心會自己接著印：沒有人負責、z-debugd 落後超過半個環、停機或兩隻 z-init 都死了。
- z-debugd **卡住**（沒死，但有字等著、連續十次檢查都沒往前）時，z-init 把它重啟。
- 請韌體代印的主控台（RISC-V 的 SBI）沒有東西可以交，照舊由核心印；z-debugd 只轉送飛行紀錄。
- 讀按鍵暫時仍請核心讀，因為 `bdm` 也要知道有人按鍵；P3 把模組搬走後改成自己讀。
- 日誌最慢晚 50 ms 才印出來：z-debugd 定時來看，核心寫日誌時不會叫醒它。要更快就得由核心送訊號，但那時核心可能正在改執行緒的資料，要另外設計。
- 定時看用的是 `libs/service` 的 `zt::poll(函式, 毫秒)`：每次醒來叫一次，不經過狀態圖。代價是閒置時半秒執行的指令從 18.4 萬變 21 萬（x86_64 模擬器），QEMU 量到閒置 CPU 0–1%；IPC 的指令數沒變。
- 兩隻 z-init 都死掉時，核心用 `Revoke` 收回主控台的中斷線：z-debugd 手上還有一份，只刪自己那格不夠。
- 測試抓不到的一點：中斷線沒有交給 z-debugd 時照樣會過，因為它每 50 ms 也會自己看一次按鍵。
- 不用另外的系統呼叫：能不能接手，由「拿不拿得到控制頁的寫入權」決定，z-init 只給 `<need console klog>` 的那一支。

### 5.2 服務故障時的流程

**z-debugd 有四張圖〔定〕**（2026-12-25；正本在 `docs/charts/`，白板 z-debugd 那三頁）。GDB、面板的停點、故障時抄現場都會停住同一支服務，放在一起會打架，所以分開：

| 圖 | 幾份 | 管什麼 |
|---|---|---|
| `z-debugd` | 1 | 主圖：序列埠現在給誰用（文字、GDB、安靜） |
| `z-gdb` | 用到才有，`gdb` state 用 `<invoke>` 叫起 | 和一個 gdb 的連線。以後走網路（§5.6）用同一張，只換傳位元組的那一段 |
| `z-target` | 每支服務一份，用到才開 | 那支服務停著還是在跑、有沒有人在看。**所有要停住、要繼續的都經過這裡** |
| `z-mailbox` | 1 | 面板送來的命令（§5.5） |

z-init 和 z-target 之間的 event：

| 方向 | event | 意思 |
|---|---|---|
| z-init → | `service.fault`、`service.trap` | 當掉了；停在停點、中斷點、走完一步 |
| z-init → | `service.held`、`service.up`、`service.gone` | 停好了；在跑了；被重啟或收掉 |
| → z-init | `target.hold`、`target.resume`、`target.done`、`cmd.restart` | 停著別重啟；繼續；抄完了，照常重啟；重啟它 |

- **停著還是在跑，以最後收到的 `service.held` 或 `service.up` 為準**。兩邊隔著通道，自己猜會猜錯。
- **z-debugd 當掉**：z-init 先清掉它留在通道裡的命令，再送 `target.gone`；停著的服務直接重啟。順序反過來，留下的 `target.hold` 會讓服務永遠停著。
- **z-debugd 重啟後先清掉所有停點**，不然服務一直停在沒有人知道的停點。
- **Ctrl+C 停住正在等訊息的服務**：用 `Suspend`，它等的那次呼叫會回 `Aborted`，框架本來就會重送（和 z-init 換人接手時相同）。
- z-init 和 z-debugd 自己不能停，`error.denied`。
- z-init 送給 z-debugd 而它不在時，直接丟掉，不送 `error.communication`，不然 `stopping` 會被 `error.*` 帶去 `gave_up`。
- z-init 用心跳看 z-debugd 有沒有卡住，卡住當成當掉。
- `<send>` 多三種對象：`#_init`（告訴 z-init「這份圖照顧的那支服務」怎麼做，只有 z-debugd 能用）、`#_target`（現在選的那支服務的 `z-target`）、`#_watchers`（正在看它的人）。
- **取消 `<invoke>` 時要先做子圖的 `onexit`**，W3C 的規定；現在 `libs/service` 直接丟掉子圖。`z-gdb` 靠它說「我走了」，不做的話服務會一直停著。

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
    D->>I: 事件 target.hold
    Note over D,I: 停著，等 GDB 說繼續
  else 沒有
    D->>I: 事件 target.done
  end
  I->>S: 重啟（或照 GDB 的指示繼續）
```

- 故障一律**先到 z-init**〔定〕，z-debugd 不在必經的路上。設計摘要 §9 原本寫直接送給 z-debugd；那樣 z-debugd 一死，所有故障都沒人接。
- z-init 等 z-debugd 最多 500 ms，沒回應就照常重啟。
- 停著給人看的服務不計入「30 秒 3 次」。
- 「照 GDB 的指示繼續」就是 S6 做好的三種故障回覆：從原指令重來、從指定位址繼續、不救（階段一 §8.5）。
- 誰有權叫 z-init 繼續執行某支服務：只有 z-debugd 那條通道。

**P2 做出來的樣子**（2026-12-25，`117069b`）

- **怎麼用**：序列埠打 `gdb z-demo` 按 Enter，再用 gdb `target remote` 接上。符號檔在 `build/<架構>/symbols/`。gdb 不告而別時，在序列埠連按三次 Ctrl+C。
- 五張圖都照原圖，沒有改；程式在 `services/debugd/`、`services/init/`。
- `z-target` 同時最多 6 份。沒有位置時，當掉的服務不抄現場、直接重啟；設停點回「滿了」。
- 改記憶體對應、同步指令快取、接手、送 event 給服務，是呼叫 z-init 做，不走圖：要馬上有結果，也不改變流程。
- 面板的 `Reload` 對服務一律回「載入失敗，保留舊的」，等 P3。
- **限制**：大家共用的直譯器裡不能放中斷點；RISC-V 沒有硬體單步，走進那裡時當成走過整個呼叫。z-debugd 自己的子圖（`z-gdb`、`z-target`、`z-mailbox`）還沒有送到面板。
- 每支服務 192 個權能格、兩隻 z-init 各 1,024 格，服務的 ELF 最多 120 頁。

### 5.3 GDB

- 支援的封包：`?`、`g`／`G`、`m`／`M`、`c`、`s`、`Z0`／`z0`、`qSupported`、`qfThreadInfo`、`vCont`、`D`，加上 `monitor state`（印出目前的 state 和正在處理的事件）。
- 中斷點只在繼續執行時才放進去，停下來就拿掉（gdb 本來就這樣做），所以跨過中斷點由 gdb 處理，z-debugd 不用另外做。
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
- **已做**（P1）：每支服務 4 頁、約 16 KB，記收到的事件、轉移、進入與離開的 state、可執行動作和時間；一筆 16 bytes 加名稱，大約 600–1,000 筆。還沒記 IPC。它一直往前寫，讀的人自己記位置，落後太多就從狀態頁補上現在的 state。服務重啟後接著寫，所以當掉前的紀錄還在。
- **不由核心記錄**。快速路徑目前 207–237 條指令，每次 IPC 多寫一筆紀錄會讓它離 200 更遠；IPC 內容核心本來也不看。
- 代價：紀錄是服務自己寫的，失控的程式可能寫壞它。所以和狀態頁一樣只當線索。

### 5.5 接上現有的 SCXML 除錯工具

- z-debugd 擁有 trace 裝置（開發版開機那一段是 `bdm` 在用，§6.2），把各服務的飛行紀錄轉成現在的 trace 格式。圖編號 = 服務編號。模擬器面板、SCXML 編輯器看到的東西和現在一樣。
- 因為是轉送，畫面會比實際慢一點點，**模擬器不能再用「看到 trace 就停 CPU」做中斷點**。改成：命令信箱新增 `SetStop`、`ClearStop`、`Continue` 三個命令 → z-debugd 寫除錯設定頁 → 服務自己停在階段一 §10.2 的五個停點。好處是只停那支服務，其他照跑；在 QEMU 和實機上也能用。
- 原有的 `Reload`、`Event` 命令由 z-debugd 轉給 z-init、對應的服務。
- **P1 做到的**（2026-12-24）：面板看得到每支服務主圖的 state 和事件，格式不變，模擬器只多認得「圖編號 64 起是服務」。在 P3 以前 `bdm` 也還在用 trace 裝置：它寫一筆時關中斷，z-debugd 的優先權又比它高，所以兩邊的紀錄不會混在一起。
- 服務重啟得太快時，面板會跳過中間幾次，只保證最後的 state 正確。
- **P2 的信箱**：P3 以前核心裡還有模組，信箱仍由 `bdm` 讀；找不到模組的命令，由它經一頁共用記憶體轉給 z-debugd，回答也從那裡拿。P3 以後 z-debugd 自己讀。這一頁的文字最多 2,048 bytes，換狀態圖的原文放不進去，等 P3。5 秒沒有回答就回「找不到模組」。
- **兩個人同時看一支服務**：GDB 正在用時，面板的 `Continue` 回 `error.busy`；設停點可以，停住時兩邊都知道。
- 看信箱是定時做的，每 50 ms 一次（和日誌一起看，2026-12-25 定；人按的命令感覺不出差別），不經過圖；真的有命令才送 `host.*` 進去，不然飛行紀錄會被洗掉。
- 還沒做：命令信箱仍由 `bdm` 處理，所以對服務送事件、熱重載會回「找不到模組」（P2）；子圖的紀錄有記，還沒轉送。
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
| `services/net/net.scxml` | P3 只從核心拿掉，不做成服務；`z-netd` 等 P7（圖在 `docs/charts/`） |
| `ai/{taiji,yang,yin}/*.scxml` | `z-taiji.elf`、`z-yang.elf`、`z-yin.elf`；圖換成 `z-taiji.scxml` 和陽、陰共用的 `z-agent.scxml` |
| `supervisor.cpp` ✅ | 拆成 z-init（重啟）和 z-yang／z-yin（診斷），見下 |
| `module_manager.cpp` | 刪掉 |
| `bdm`、trace、命令信箱 | 都只留在開發版，z-init 載入後失效（§6.2） |
| `kernel.scxml` | **留在核心〔定〕**：只跑開機那一段，進到 `idle` 就不再執行 |

### 6.1 重啟歸 z-init，診斷歸 AI〔定〕

1. 服務故障，z-init **立刻**照規則重啟，不等 AI。這是階段一已有的機制。
2. 同時送 `service.fault` 給 z-taiji，z-taiji 轉給值班的 z-yang 或 z-yin。圖裡的 `#_supervisor` 改成 `#z-taiji`。
3. 值班的進入 `diagnosing`，看**現場頁**，提出修正（`agent.propose`）：**換一份狀態圖**，或「沒辦法」（`agent.unknown`）。
4. z-init 的 `z-fix` 檢查後換上去，重啟那支服務，**試用 30 秒**。30 秒內又故障就退回原本那份，並記住這份不行。一次只試一個，其他的直接回 `fix.rejected`。

圖都在 `docs/charts/`（2026-12-25 補完）：

| 圖 | 誰跑 | 做什麼 |
|---|---|---|
| `z-taiji` | z-taiji | 選誰值班；值班的不在了就換另一支；要求互換時，對方也在才換 |
| `z-agent` | z-yang、z-yin 各一份 | 值班：找原因、提案；訓練：階段三才有內容 |
| `z-fix` | z-init，一份 | 檢查提案、試用、退回。✅ 新版已換上（P3-6） |
| `z-service`、`z-init` | z-init | ✅ 新版已換上（P3-2） |

✅ 已做（P3-4，2026-12-25，`b03a4ed`）。提案的規則：同一個 state 連續兩次、而且用的是換過的圖，才提案；其他的記一行日誌。誰看得到現場頁、誰可以送 `fix.*`，由 `services.xml` 的 `<need scene="1"/>` 決定。

**試用中 z-init 換人，接手的接著做完〔定〕**（2026-12-25 使用者決定；圖是 `z-fix.scxml`，每個 state 都在 `class fix`；✅ P3-6，`bb2df01`：換圖中、試用中、退回中各弄死主 z-init 一次，接手的都接著做完）

- **為什麼**：原本接手的從 `idle` 開始，新圖沒試完就被留著用。它要是壞的，AI 再提案會被 `error.same` 擋下，那支服務最後被放棄，退不回去。
- **服務表多記一筆**：哪一支、做到哪一步（沒有、換圖中、試用中、退回中）。**先記，再動手**；做到一半當掉，接手的重做一次，做兩次結果也一樣。

| 函式 | 做什麼 | 送什麼 |
|---|---|---|
| `adopt()` | 看服務表上一隻做到哪一步 | `fix.none`、`fix.switching`、`fix.trying`、`fix.undoing` |
| `idle()` | 服務表記「沒有」 | 不送 |
| `checking()` | 檢查提案 | `done`、`error.*` |
| `applying()` | 記「換圖中」，再換上新的圖 | `done` |
| `trial()` | 記「試用中」，開始算 30 秒 | `timeout` |
| `reverting()` | 記「退回中」，再換回原本的圖，記住這份不行 | `done` |

- 記著「試用中」、但那支服務現在這一代不是用新的圖啟動的，`adopt()` 要送 `fix.switching`，不然試的是舊圖。
- 接手後 30 秒從頭算；服務已經在用新的圖就不重啟，和「換人接手，其他服務不受影響」一致。
- z-init 換人的那一瞬間剛好當掉的那一次不算進試用；圖真的壞，下一次就會退回。
- 退回時服務會重啟兩次（它本來就在重啟途中）。結果是對的，不改。

- **角色會重說**：z-taiji 每 10 秒、以及有服務起來時，再送一次 `taiji.monitor`／`taiji.train`。event 漏掉一次，最多 10 秒就補回來，不會一直沒人值班。
- **z-agent 一張圖兩支服務用**（2026-12-26 使用者決定改名，原本叫 `z-watcher`）：class 是 `agent`，兩個執行檔連同一份。框架要允許主圖的名稱和服務名稱不同。
- **現場頁**：z-init 重啟服務前寫的（哪一支、停在哪個 state、第幾次、當掉的原因），z-taiji、z-yang、z-yin 只能讀。z-debugd 抄的完整現場照舊留給人看；AI 不靠它，z-debugd 不在時診斷照常。
- 忙的時候又有服務當掉，值班的先記下來（`fault.pending`），做完手上的再看。

- 本階段的診斷仍是規則：同一個 state 連續故障，就換回內建的圖；已經是內建的，就回 `agent.unknown`。所以提案只有「換回內建的圖」一種，不必傳圖的原文。階段三把這一步換成模型，介面不變。
- **AI 不能直接動別的服務**：它只能提案，決定權在 z-init。AI 三支全死，系統只是少了診斷。
- 值班的那支自己故障時，z-taiji 收到 `peer.down`，由另一支接手。原本的 `ai.fault` 不用了。

### 6.2 `bdm`：只留在開發版，z-init 載入後失效〔定〕（2026-12-23 使用者決定）

**`bdm`**（Boot Debug Monitor，開機除錯）現在是核心裡最低優先權的執行緒，還兼著跑沒搬出去的 5 個模組。P3 把模組搬走後，它變成 `kernel.scxml` 叫起的一張子圖，就是下表的樣子。它不是服務，不加 `z-`。

| | 開發版 | 出貨版 |
|---|---|---|
| 開機到 z-init 載入 | `bdm` 跑 `kernel.scxml`，接 trace 和命令信箱：面板即時看得到開機流程，也能停在某個 state | 沒有 `bdm`；核心直接跑完 `kernel.scxml`，沒有 trace 和命令信箱 |
| z-init 載入後 | `bdm` **失效**，不再執行 | — |
| z-init 載入失敗（`degraded`） | `bdm` 繼續有效，可以看停在哪個 state、送事件重試 | 只在螢幕和序列埠印出原因 |

- **失效的時間點**：z-init 回報 `ready`、`kernel.scxml` 進到 `idle` 之後。失效時依序：不再收命令 → 放掉 trace 裝置，由 z-init 收著，等 z-debugd 啟動再交給它 → 子圖收掉，不再執行。
- **失效後不會再活過來**，兩隻 z-init 都死了也一樣（見下面的 `root.lost`）。所以熱更換核心時沒有 `bdm` 的狀態要交接；新核心接手時直接在 `idle`，不經過 `boot`，自然就沒有 `bdm`。
- `bdm` 裡只剩 `kernel.scxml`。5 個模組在兩種版本都搬出去，不留在開發版的 `bdm` 裡，否則兩種版本跑的東西不一樣，測了也不算數。
- 出貨版在編譯時拿掉 `bdm`、trace、命令信箱，不是用設定關掉。✅ P3-6：`scripts/build.sh <架構> release`，同一套測試也跑出貨版（75 種；少的 3 種是 gdb）。
  - 還留著的有 `DebugPutc`、`DebugGetc`、`DebugIpc` 和核心的 `test_*`，測試要靠它們。真的出貨前要決定拿不拿掉（階段五）。
- **用 `<invoke>` 掛在 `kernel.scxml` 上〔定〕**（2026-12-25）。什麼時候有效、什麼時候失效，全部由圖決定，程式裡不另外判斷：

```xml
<scxml name="kernel" initial="boot" …>
  <state id="boot" initial="console">
    <invoke id="bdm" type="scxml" src="bdm.scxml"/>     <!-- 進入 boot 就有，離開就收掉 -->
    <state id="console">…</state>  …  <state id="root">
      <transition event="done" target="idle"/>          <!-- z-init 準備好：離開 boot，bdm 失效 -->
      <transition event="error.*" target="degraded"/>
    </state>
    <state id="degraded"><transition event="retry" target="root"/></state>   <!-- 還在 boot 裡，bdm 繼續有效 -->
  </state>
  <state id="idle"/>
  <final id="panic"/>
</scxml>
```

  - 用的是「同一支程式裡的子圖」（`type="scxml"`，階段一 §8.7）。不能用 `zeton:service`：那要由 z-init 啟動，而 `bdm` 在 z-init 之前就要用。
  - `bdm.scxml` 只管主機命令。按鍵和 20 秒計時以後由 z-debugd、z-init 做（§5.1、下面的 K8）；trace 是直譯器自己送的，不用 state。收掉時的動作是放掉 trace 裝置。

```xml
<scxml name="bdm" initial="waiting" …>
  <state id="waiting"> <!-- 等命令：每 10 ms 看一次信箱，有命令才進圖 -->
    <transition event="host.command" target="serving"/> <!-- 有命令 -->
  </state>
  <state id="serving"> <!-- 做命令：送事件、熱重載 -->
    <transition event="done error.*" target="waiting"/> <!-- 做完／命令看不懂 -->
  </state>
</scxml>
```

  - **「CPU 醒來」不是事件，定時看信箱也不進圖**：一秒 100 次，會把面板洗掉。看到命令才送 `host.command`（2026-12-25 改；原本每次都送 `timer.poll`）。
  - 程式放在 `bdm.cpp` 的 `class bdm`：`serving()` 一個函式，不散在 `module`、`klog` 裡（階段一 §10.2）。
  - 兩張圖在同一條執行緒上輪流跑，所以 `bdm` 只能在兩步之間做事；某一步的動作卡死時它幫不上忙，要用模擬器停整台機器。
  - `idle` 之後，這條執行緒就只會睡，它就是 idle 執行緒，不必另外建一條。
  - 核心的直譯器宿主要補 `on_invoke`、`on_cancel`，只收 `type="scxml"`；`zeton:service` 照舊拒絕載入。
  - **出貨版沒有 `bdm`**：建置時從同一份 `kernel.scxml` 自動拿掉 `<invoke>` 那一行，不另外維護一份圖。不能留著讓它載入失敗：那會送出 `error.invoke.bdm`，被 `error.*` 接住，結果是停機。
  - 已用 `libs/scxml` 在主機端跑過上面的圖：正常開機在進 `idle` 前收掉、`error.root` 進 `degraded` 時還在、重試成功後收掉、`panic` 時收掉。
- idle 執行緒兩種版本都有，就是上面那條。

✅ **已做**（P3-5，2026-12-25，`65cc89e`），和上面不同的：

  - `modules` 沒有事做了，拿掉，`ipc` 直接到 `statemap`。
  - `bdm` 不能換 `kernel` 的圖：開機做過的事不能重來。`Reload kernel` 一律回失敗，改檔案下次開機才用。
  - trace 裝置記完「進入 `idle`」才放掉，不然面板會停在 `root`。
  - 面板可以換**服務**的圖：z-init 檢查讀不讀得懂、名稱對不對，好的才換上去並重啟，最大 32 KB。少了程式要的 state 就不換、不重啟，面板說明是少了哪一個（P3b）。開機檔放的壞圖照舊由服務自己退回內建的。
  - 停機時要關掉計時器和中斷控制器，不然 ARM、RISC-V 會空轉。

- z-debugd 還沒接手 trace 的那一小段，面板暫時沒有更新；服務的飛行紀錄照記，接手後補得回來。
- **實機收日誌後自動重開機**（`docs/實機測試.md`；✅ P3-6，實機上也正常）：由 z-init 計時，時間到（`reboot.due`）再請核心把日誌收尾、重開機（K8）；圖是 `z-init.scxml` 的 `rebooting`。驗收還沒做完就再等，最多 2 分鐘，核心拒絕就回去照常照顧服務。核心自己當掉時的自動重開機不變，仍由核心處理。z-init 兩隻都死時走下一項，同樣要先收尾日誌；這種開機在開發版也會重開，不停住。
- `root.lost`（兩隻 z-init 都死）改由核心直接處理，不再推動狀態圖：開發版印出兩隻 z-init 的現場後停住、保留記憶體給模擬器查；出貨版重開機。`degraded` 這個 state 只剩「開機時 z-init 起不來」一種情況。
- 除了只在開機時用到的 `kernel.scxml`，核心不再有模組的可變資料，核心熱更新才有條件做。還留在映像裡、要另外搬的幾項，列在 `Zeton-系統熱更新設計.md` §3。

## 7. z-shell

- 一支普通服務，沒有特別的權能。輸入來自 z-debugd（序列埠）和 z-inputd（鍵盤），輸出到 z-debugd 和 z-gfx。
- **圖已補完**（2026-12-25）：`docs/charts/z-shell.scxml`、`z-session.scxml`，和 `next/z-debugd.scxml`。
- 它能做的事全靠 z-init 的一個**管理端點**：z-shell 拿到的權能帶著自己的 badge，z-init 看 badge 決定准不准。
- **這是多人系統**（2026-12-25 使用者決定，`Zeton-多人使用設計.md`）：之後每個登入的人有自己的一份 z-shell。**P4 先留位置**：
  - z-init 查 badge 得到「是誰、什麼身分」，命令表的每一筆寫明誰能用；先只有一個管理者。
  - 工作記著是誰的，只有本人和管理者能看、能取消。
  - 送字的那幾支送給 `#_terminal`，不寫死 `#z-shell`；是誰寫在 `services.xml`，P4 填 `z-shell`。

| 指令 | 做什麼 | 需求 |
|---|---|---|
| `ps` | 每支服務的 state、優先權、重啟次數、記憶體 | R5 |
| `state <服務>` | 目前的 state 集合、最近 20 筆飛行紀錄 | R7 |
| `send <服務> <事件>` | 送一個事件 | R13 |
| `kill <服務>` | 製造故障（走正常的故障流程） | R13 |
| `restart <服務>` | 重啟並把次數歸零，用來救回「放棄」的服務 | R9 |
| `reload <服務> [檔案]` | 換狀態圖；檔案從 z-fsd 讀 | R2 |
| `update <服務> <檔案> [now]` | 換成新的 ELF（§4.4）；檔案從 z-fsd 讀。`now`：不等舊版的連線結束 | R11 |
| `add <檔案>`、`remove <服務>` | 執行中加入、移除服務（§4.5） | — |
| `rollback <服務>` | 退回換版前的 ELF | R11 |
| `gdb <服務>` | 序列埠切到 GDB 模式 | R3 |
| `mount <分區>`、`umount <分區>` | 掛載、卸載（§9.2） | — |
| `find <字>` | 照檔名、日期、種類找檔案（P5）；用意思找是階段三 A5c | — |
| `log`、`dev`、`ls`、`cat`、`net` | 日誌、裝置、檔案、網路狀態 | — |

- `kill`、`send`、`gdb` 只有開發版有。`update` 在有簽章檢查以前也只有開發版有。
- P4 先做不需要磁碟和裝置的：`ps`、`state`、`send`、`kill`、`restart`、`gdb`、`log`。其他跟著各自的步驟加。

**每個終端機一份 `z-session`〔定〕**（2026-12-25）：序列埠一份、鍵盤加螢幕一份，之後走網路的每條連線一份。

- 一邊在等很久的命令，另一邊照常能用。結果只印到下命令的那個終端機。
- 終端機能不能用，由送字的那支說：`term.ready`（可以）、`term.gone`（暫時不行，例如序列埠交給 GDB）、`term.none`（這台沒有）。z-session 進 `offline` 時問 `term.query`，5 秒沒回答再問；等命令時每 30 秒也問一次。
- 兩個終端機同時要改同一支服務時，由 z-init 擋：後來的收到 `error.busy`。
- 主圖 `z-shell` 只管「還有沒有終端機」，看板會標出來。

**字不經過圖〔定〕**：每 50 ms 收一次，打字、退格、印字都在 `class session` 裡做；按了 Enter 才送 `line.ready`，Ctrl+C 才送 `key.cancel`。

- 序列埠上日誌和命令列共用一條線。打到一半的那一行放在共用頁，z-debugd 要印日誌時，先清掉那一行、印日誌、再把那一行印回來。所以打字不會被日誌切斷。
- 輸出排隊滿了就下次再寫，不停下來等。
- `offline()` 要放開所有按著的鍵：鍵盤當掉時收不到「放開」，不清的話 Ctrl 會一直算按著。

**命令怎麼執行**

| 種類 | 例子 | 怎麼做 |
|---|---|---|
| 短的 | `ps`、`state`、`kill` | `running()` 對 z-init 的管理端點 `Call` 一次，當場有結果，送 `done` |
| 長的 | `restart`、`update`、`mount` | `Call` 拿到工作編號，送 `job.started`；`working()` 每秒問一次做到哪裡。結果是問來的，不靠通知，所以不會漏 |
| 一直印的 | `log` | 也在 `working`，直到按 Ctrl+C |
| `gdb` | | 送 `cmd.gdb` 給 z-debugd。成功時序列埠會交出去，先收到 `term.gone`；5 秒沒動靜就印「叫不起來」 |

- z-init 接到長的工作只記下來就回覆，不能讓 `Call` 等著。工作記在服務表裡，z-init 換人後接手的那隻照樣答得出來；答不出來就是 `error.job`。
- **取消**：Ctrl+C 後請它停下來，最多等 5 秒。已經改到一半的（例如正在換版）由做的人自己收好，不會留一半。5 秒停不下來就說「它還在做」，不再等。
- 終端機中途不見了（拔線、進 GDB），工作照做，只是沒有人看結果；之後用 `ps` 看得到。

**危險的命令要先問〔定〕**：`add`、`remove`、`update`、要連帶停掉別人的 `umount`。

- `confirming()` 印出會多給哪些權限、會影響誰，要打 `yes`。打別的、按 Ctrl+C、30 秒沒回答、終端機斷了，都算不同意。
- 同意的是印出來的那一份：`Call` 帶著它的檢查碼，z-init 發現內容變了就拒絕，要重問。
- 檢查的是 z-init，不是 z-shell。z-shell 只負責問，它壞了也不會多拿到權限。

**先做到不用 AI 也好用〔定〕**（P4；2026-12-26 使用者決定命令要人性化，AI 的部分在階段三 §6）：

- 打錯命令時，`parsing()` 找最像的：「沒有 `resart`，是不是要 `restart`？」只提示，不自己執行。
- 錯誤用中文說清楚，附上下一步，例如「z-netd 正在被別的終端機修改，等它做完再試」，不要只印 `error.busy`。
- `help` 照要做的事分類，不是照字母排；`help <命令>` 有一個例子。
- 收得了中文（UTF-8）：退格一次刪一個字，中文算兩格寬。這樣從序列埠就能打中文，階段三直接接得上。

**走網路時的配對碼不在這裡**：由 `z-dbgnet`（§5.7）管，配對成功才送 `term.ready`，所以 z-shell 看不到沒配對的連線。

| 函式（`class session`） | 做什麼 | 送什麼 |
|---|---|---|
| `offline()` | 放開按著的鍵、丟掉打到一半的字，開始算 5 秒 | `timeout` |
| `online()` | 接上字的佇列，開始每 50 ms 收字 | 不送 |
| `prompt()` | 印提示字，每 30 秒一次 | `line.ready`、`timeout` |
| `parsing()` | 查命令表、檢查參數 | `done`、`line.empty`、`command.risky`、`error.*` |
| `confirming()` | 印出會改什麼，開始算 30 秒 | `answer.yes`、`answer.no`、`key.cancel`、`timeout` |
| `running()` | 交給 z-init 或那支服務，開始算 5 秒 | `done`、`job.started`、`error.*`、`timeout` |
| `working()` | 每秒問一次進度 | `job.done`、`job.failed`、`error.*`、`key.cancel` |
| `cancelling()` | 請它停下來，開始算 5 秒 | `job.done`、`job.failed`、`error.*`、`timeout` |
| `printing()` | 印結果，一次印不完就分段 | `done`、`key.cancel` |
| `absent()` | 停止收字，每 30 秒問一次 | `timeout` |

主圖 `class shell`：`waiting()` 在看板標「沒有終端機」，`serving()` 標出有哪幾個。

## 8. 裝置與驅動

### 8.1 z-devd：只探測，不給東西

1. z-init 給 z-devd：ACPI 表或 DTB 的唯讀頁、PCI 設定空間。
2. z-devd 列舉裝置，逐一回報：種類、暫存器位址與大小、中斷、**怎麼讓它停下來**（§8.5）。
3. z-init 對照 `services.xml` 的 `device="…"`，從裝置 Untyped 切出那幾頁，連同 IrqHandler 交給驅動。
   - **不認得的也要記下來**：廠商和產品編號、類別。USB 的由 z-usbd 記（`ignored` 時，連描述資料一起），`devices` 命令列得出來。階段三的 AI 要靠它寫驅動（2026-12-26 使用者決定）；現在只記，不做別的。
4. 列舉完 z-devd 就睡著。它重啟後再回報一次，z-init 發現已經配好的就略過。

**圖已補完**（2026-12-25）：`docs/charts/z-devd.scxml`，`class devd`。

- **一個一個回報**：每個裝置一次 `Call`，z-init 寫進服務表才回覆。做到一半 z-init 換人，那次 `Call` 會失敗，重送同一個就好；z-init 用「在哪條匯流排的哪個位置」認裝置，收到兩次也只算一個。
- **停機動作的格式**：最多 4 步，每一步是「位址、幾個位元組、寫什麼、讀回來要看哪些位元、等於多少才算停好」。z-init 照著做，不用認得裝置。z-devd 說不出怎麼停的裝置，不給它 DMA 記憶體。
- 表壞了（`error.table`）就只靠 PCI；沒有 PCI 就只報表上的。兩個都沒有也照樣開機。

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
- **開機分兩步，圖上也是兩格**（z-blkd、z-nicd 一樣）：`probing()` 重設、認裝置、談功能，讀回來確認裝置接受；`queueing()` 排好佇列記憶體，最後才告訴裝置「可以開始」。哪一步失敗，看板就看得出來。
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
| z-nicd | 收、送各一條封包佇列，共享記憶體 | 掉的封包不補；送 `nicd.down`、`nicd.up` 給 z-netd |

- x86 實機另外做 PS/2 鍵盤（R13）：放在 z-inputd，用 IoPort 權能，沒有 DMA。
- 序列埠輸入一直可用，所以沒有鍵盤驅動也能操作。

**三支的圖都已補完**（2026-12-25）。state 的函式做什麼寫在圖的註解裡，這裡只寫圖上看不出來的。

**z-blkd**（`class blkd`）

- 一個請求 5 秒沒做完，就當成裝置壞了，重設。
- `disk.ready`、`disk.lost` 都帶一個數字，說是第幾次準備好；之後每個請求都要帶著它，對不上就回 `Aborted`。這樣重設以前送的寫入，不會在重設以後才寫進去。
- 排空失敗就是寫入失敗：回錯誤給 z-fsd，由它改成只給讀（§9.2）。驅動自己不重試寫入。

**z-inputd**（主圖 `class inputd`，每個鍵盤一份 `z-keys`，`class keys`）

- virtio、PS/2、每個 USB 鍵盤各一份，可以同時用，按的字都進同一個終端機。一個壞了，別的照常。
- 壞掉的（30 秒內超過 3 次）不再試，要拔掉重插或換一個。
- 都沒有才送 `term.none`；都在重設時送 `term.gone`。
- 離開 `ready` 時，按著的鍵都補送一次「放開」。

**z-nicd**（`class nicd`，每張卡一份）

- 開發版的 `netlog`（§5.6）可能正在用這張卡。`taking()` 先請 z-init 讓核心停用它，確定停了才碰裝置。出貨版沒有 `netlog`，直接過。
- 只要線不通或在重設就說 `nicd.down`。z-netd 來問時一定回答：接著是 `nicd.on`，沒接是 `nicd.down`，沒有卡是 `nicd.none`。
- `nicd.up`、`nicd.on` 都帶著「第幾次接上」。z-netd 發現次數變了，就知道中間斷過、可能換了網路。

## 9. 上層服務

### 9.1 z-gfx

- 擁有 framebuffer。提供「文字區塊」：上半部服務看板（z-init 的資料）、下半部 z-shell。
- 沒有視窗；圖形只有 P6 的方塊、線、字（下面「在螢幕上看 state」）。
- 圖裡的 `display.found` → `probing` → `native`（顯示卡驅動）保留，virtio-gpu 之後再接。

**文字頁〔定〕**（2026-12-25，P3）：看板的字放在一塊共用記憶體，z-init 寫、z-gfx 只能讀。

- z-gfx 每 100 ms 看一次，只畫有變的字。這件事不進圖。
- z-gfx 不在時，z-init 自己從同一頁畫。所以換人畫時內容不會不見，畫面的樣子也一樣；看板的程式只有一份。
- z-shell 之後有自己的文字頁，z-shell 寫、z-gfx 讀。畫面上半是看板（最多一半高，放不下就輪流顯示），下半是 z-shell，P6 做。
- 停在停點時字還在，畫面只是不動。
- ✅ 文字頁和下面的「文字版」已做（P3-1，2026-12-25，`470afa9`）：3 頁，兩隻 z-init 共用，換人接手時字和日誌都還在。寫字、畫字在 `libs/text/`，之後 z-gfx 用同一份。沒變的行和頁直接跳過，不然閒著時會多花兩倍多 CPU。

**誰在畫，由 z-init 的 `z-screen` 決定〔定〕**：任何時候只有一邊在畫。

1. z-gfx 一進 `claiming` 就送 `gfx.want`，1 秒沒回答再問。
2. z-screen 先把「借給 z-gfx」記進服務表，再停筆，最後才送 `screen.yours`。z-init 當掉換另一隻，看服務表就知道現在歸誰。
3. z-gfx 當掉：`peer.down.z-gfx` 要在**收回它的記憶體之後**才算數，z-init 這時才畫回看板。
4. z-gfx 還在、但字變了 1 秒都沒畫：送 `cmd.restart` 給它的 `z-service`，由它重啟。停在停點不算。
   - 看的是它的**進度有沒有往前**（狀態頁的 `progress`，只有 z-init 看），不是有沒有跟上。字一直在變時它永遠慢一步，看「跟上」會誤判。
   - 這種重啟**要算進「30 秒內超過 3 次」**。使用者自己下的 `restart` 才歸零（§7）。不然每次都卡住的 z-gfx 會永遠重啟下去。
5. 沒有螢幕，或核心正在用畫面收日誌（實機測試）：回 `screen.none`，z-gfx 進 `headless`。

✅ 已做（P3-3，2026-12-25，`8914393`），`probing()`、`native()` 先留空。驗收：只有 z-gfx 在畫；殺掉它時 z-init 接著畫；卡住 1 秒會重啟；放棄後由 z-init 一直畫；隨機弄死 z-init 20 次後還是剛好一邊在畫。

**每個 state 都有自己的函式**，都在 `class gfx`（2026-12-25 補）：

| 函式 | 做什麼 | 送什麼 |
|---|---|---|
| `gfx::claiming()` | 開始算 1 秒 | 時間到 `timeout` |
| `gfx::showing()` | 接上文字頁和畫面，開始每 100 ms 看一次 | 接不上 `error.map` |
| `gfx::framebuffer()` | 改畫到韌體給的畫面，整個重畫 | 不送 |
| `gfx::probing()` | 連上顯示卡驅動、問解析度（之後做） | `driver.ready`、`driver.lost`、5 秒 `timeout` |
| `gfx::native()` | 改畫到顯示卡，整個重畫（之後做） | 不送 |
| `gfx::headless()` | 停止看文字頁、放掉畫面 | 不送 |

**在螢幕上看 state**（2026-12-25 使用者提出）：分兩步。

| | 樣子 | 什麼時候 | 誰畫 |
|---|---|---|---|
| 文字版 | 選一支服務，列出它所有的 state，標出現在在哪一個；旁邊是中文說明和最後一個 event | P3，和文字頁一起做 | z-gfx；它不在時是 z-init |
| 流程圖 | 方塊、箭頭，現在的 state 亮起來，和 J.A.R.V.I.S 面板差不多 | P6 | 只有 z-gfx |

- 文字版：state 的名稱和順序取自內建的圖，現在的 state 取自服務的狀態頁。縮排表示 state 包在哪一個裡面。鍵盤還沒做好以前，自動輪流顯示每支服務，每支 3 秒，剛當掉的優先；P4 起由 z-shell 的命令選。
- 說明在 `.scxml` 的註解裡，執行檔裡的圖可能沒有帶註解，所以由建置工具另外抽成一張表：`services/states.tbl`（15 KB，`tools/states` 產生），裡面有名稱、縮排、說明，和用到的中文字點陣。字型是 5,807 個常用字；用到沒有的字，建置時會提醒，畫面上是方框。
- 畫面小就少留幾行日誌；還是放不下，就以現在的 state 為中心，標題寫第幾到第幾個。沒啟動的服務不列。
- 流程圖：z-gfx 加三種圖形——方塊、線、字。位置由建置工具先算好（和白板同一套排法：state 由上往下的直列），執行時不排版，只換顏色。圖比螢幕高時可以上下捲，換 state 時自動捲到現在那格。
- 流程圖由另一支服務畫，用 `start="invoke"` 需要時才載入，關掉就收掉；它只讀圖和狀態頁，不能動別的服務。`z-gfx.scxml` 不用為它改。
- 兩種都只是看。要停、要單步，走 z-debugd（§5）。

### 9.2 z-fsd

- 讀 GPT／MBR 和 FAT32，**唯讀**。用途是從 ESP 讀新的狀態圖。
- 資料來自磁碟，一律當成不可信：叢集鏈要防繞圈，所有長度檢查範圍。測試用隨機改壞的映像。
- P5 只有唯讀。寫入（P12，§9.5）和掛載、卸載在後面補上。

**掛載與卸載〔定〕**（2026-12-23 使用者決定；FAT32 讀寫做完後接著做，P12）

- **由 z-fsd 做，不在微核心裡**。核心照舊不懂檔案系統，磁碟內容壞掉最多讓 z-fsd 重啟。
- 三種圖：`z-fsd` 一份（主圖）、`z-disk` 每顆磁碟一份、`z-volume` 每個分區一份。每顆磁碟分開，拔掉隨身碟才不會連累硬碟。
- 每個分區各跑一份 `z-volume.scxml`：

| state | 做什麼 | 去哪裡 |
|---|---|---|
| `absent` | 沒有裝置 | 裝置出現 → `checking` |
| `checking` | 認格式、檢查 | 好 → `mounted`；上次沒卸載 → `repairing`；認不得或壞了 → `rejected` |
| `repairing` | 清掉上次斷電留下的半成品 | 做完 → `mounted`；收不好 → `mounted`，但只給讀 |
| `mounted` | 可以用 | 要求卸載 → `unmounting`；被拔掉 → `absent` |
| `unmounting` | 不收新的請求，寫完手上的，標成乾淨 | 寫完 → `unmounted`；寫不進去 → 回 `mounted` 並說原因 |
| `unmounted` | 可以安全拔掉 | 要求掛載 → `checking`；被拔掉 → `absent` |
| `rejected` | 不能用，說明原因 | 被拔掉 → `absent` |

- 裝置出現就自己掛載。隨身碟的插拔要等 P13，之前用 virtio 磁碟測。
- 掛載點用固定的名稱：開機分區 `/boot`，資料分區 `/data`，其他依序 `/vol1`、`/vol2`。
- 還有檔案開著時，卸載要等它們關掉；10 秒還沒關就回報是哪支服務在用，不硬卸。
- 沒卸載就拔掉：開著的檔案都回錯誤，還沒寫進去的會不見。已經寫完的檔案不受影響。
- **開機分區也能卸載**：開機檔都已經在記憶體裡，不影響執行，只是不能再從它讀檔或存檔。

**圖已補完**（2026-12-25；`class fsd`、`class disk`、`class volume`）。圖上看不出來的：

- **只給讀和可以寫是同一個 `mounted`**，用一個記號分。P5 全部只給讀；P12 起只有資料分區可以寫。寫失敗一次就改成只給讀，要卸載再掛載才恢復，免得越寫越壞。
- **磁碟重設時，開著的檔案不斷**：`z-disk` 停在 `paused`，讀寫先排著，最多等 10 秒。回來後先在 `verifying` 核對磁碟識別碼和分區表，都一樣才繼續；換了一顆就全部當成拔掉。
- 磁碟又說一次「好了」也要核對。中間那句「拔掉了」可能漏聽，不核對會寫到另一支隨身碟上。
- 真的拔掉再插回同一支，算是新的磁碟：開著的檔案都回錯誤，因為它可能在別的電腦上改過。
- **測不到的情況**：驅動剛好在重設，而且「拔掉了」也漏聽，同一支隨身碟在 10 秒內拿去別台改過又插回來。識別碼一樣，看不出來。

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

- 第一版只有 FAT32，所以 `z-volume.scxml` 上還沒有這種 state；真的要加第二種格式時才畫。

- z-fsd 管名稱、權限、誰開了哪個檔案；格式服務只負責看懂那個分區。它只能讀寫**那一個分區**，由 z-blkd／z-usbblkd 看 badge 限制，碰不到別的分區。
- 所以加一種格式要三樣：一支服務、圖上一個 state、`services.xml` 一筆。z-fsd 的程式不用改。
- 格式服務壞掉只影響那個分區，z-init 照常重啟它；已有的格式服務照 §4.4 熱更換。
- 第一次加入新格式也不用重開機，照 §4.5。

### 9.3 z-netd

- ARP、IPv4（不支援分段）、ICMP echo、UDP、DHCP。流程照 `docs/charts/` 的 `z-netd`、`z-link`，取代現有的 `z-netd.scxml`。
- 驗收用途：拿到位址、回應 ping、把日誌用 UDP 送到開發機。

**兩張以上的網路卡**（2026-12-23 補）

- **每張卡各跑一份 z-nicd**，名稱帶編號：`z-nicd.0`、`z-nicd.1`。各自的位址空間、各自只碰得到那一張卡；型號不同就用不同的驅動程式。清單仍只寫一筆，z-init 依找到幾張卡啟動幾份。磁碟等其他驅動也一樣。
- **z-netd 只有一支，管所有的卡**。每張卡各自的 IP、各自 DHCP，各跑一份 `z-link.scxml`；主圖 `z-netd` 只管「還有沒有網路」。
- 新的連線走哪張：先看目的地是不是在某張卡的區域網路裡，不是就走優先的那張；那張斷線就改用另一張。
- 已經建立的 TCP 連線綁在原來那張卡的 IP 上，**不會搬到另一張**。不做兩張卡合併頻寬（bonding）。

**圖已補完**（2026-12-25；`class netd`、`class link`、`class tcp`）。圖上看不出來的：

- **固定 IP**：`services.xml` 裡每張卡可以寫位址、遮罩、路由、DNS，沒寫就用 DHCP。固定的沒有租期，也不等伺服器。
- **位址重複**：拿到位址先用 ARP 問三次有沒有人在用。有人回答就不用它，看板寫出對方的 MAC，10 秒後再試；用到一半發現也一樣。DHCP 給的要用 `DECLINE` 退回去。
- **哪張卡優先**：清單裡有寫就照寫的，沒寫就用編號小的。
- **找不到 DHCP 伺服器**：隔 4、8、16、32、60 秒再問，之後每 60 秒一次，不放棄。不自己編位址（169.254）。
- 有位址時每 30 秒問一次線還在不在；漏聽「拔掉了」最多慢 30 秒。
- **先拿到位址的先用**：第二張卡還在要位址時，第一張照常。

換版時的差別：

| 換什麼 | 一張卡 | 兩張卡 |
|---|---|---|
| z-nicd（驅動） | 交接（§4.4），停一下，連線不斷 | 一次換一張，另一張照常 |
| z-netd | 交接（§4.4），連線不斷 | 交接；新版讀不懂舊狀態時，改用下面的方法 |

新版 z-netd 讀不懂舊狀態、不能交接時，有兩張卡還可以各管一張（§4.4 的新舊並存）：

1. 把一張卡（B）空出來：新的連線先都走另一張（A），等 B 上的連線結束。
2. 新版 z-netd 接手 B，拿到 IP、試得通，新的連線改走 B。
3. 舊版留在 A，等 A 上的連線結束後移除，A 也交給新版。

- 條件是兩張卡都連得到同樣的地方；不是的話只能先停再換，並先說明連線會斷。
- 這個做法和 `now` 一樣可以不等，等不到就由使用者決定要不要切斷。
- 換手的是整張卡，兩版從來不會同時碰同一張。所以「獨占」是以**一個裝置**為單位，不是以服務為單位。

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
- 使用者當掉時，pool 收到 `peer.down`，把它手上的緩衝收回。**帳本記的是「哪支服務的第幾代」**，只收當掉的那一代；它已經重啟、又拿了新的緩衝時，新的不動。
- 正在收的時候又有一支當掉，先記下來，收完接著收（`reclaim.pending`），不會漏。
- 緩衝的記憶體由 z-init 出，和 pool 自己的分開。pool 重啟時從它的帳本頁（有檢查碼）還原；帳本壞了就整池重來，所有使用者收到 `peer.down`。
- 本階段沒有真的 AI 使用者，用一對測試服務驗證。
- 圖已補完（2026-12-25）：`docs/charts/z-tensor-pool.scxml`，`class tensor_pool`。整池重來時換一個世代，舊的描述符全部拒收。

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

- TCP 放在 z-netd。P11 先只做主動連出去，加上 DNS；讓別人連進來是 P16（`Zeton-多人使用設計.md` §5）。
- TLS 另外一支 `z-tlsd`：金鑰和解析封包的程式分開，z-netd 被攻破也拿不到金鑰。
- **密碼演算法不自己寫**，用現成的 Mbed TLS〔定〕。只有 z-tlsd 連結它，對外的介面是我們自己的，所以要換函式庫或補安全漏洞時，照 §4.4 熱更換 z-tlsd 就好，不用重開機。它用「新舊並存」的方式換，進行中的連線不會斷。版本固定、原始碼放進版本庫，並附上授權條款。
- **圖已補完**（2026-12-25）：每條 TCP 連線一份 `z-tcp`（z-netd 跑），每條加密連線一份 `z-tls`（z-tlsd 跑），主圖是 `z-tlsd`。資料不經過圖。
  - 連不上要說得出原因：沒有這個名稱、對方不收、憑證過期或名稱不符、談不攏、等太久。原因記在那條連線的端點，用的服務下一次 `Call` 就拿到。
  - **對方沒說再見就斷線，標成「資料可能不完整」**，不能當成下載完了。不然中間的人可以把檔案切掉一半。
  - 網路斷了：那張卡沒有位址時，上面的連線馬上結束，不等逾時；線很快接回來也不接續，由用的服務重連。
  - 用的服務當掉：它的連線都收掉，沒送的丟掉。
  - z-tlsd 的 `serving` 每 30 秒問一次網路還在不在；手上的連線不受這個影響，各自看自己的 TCP。
  - 一條連線的圖約 14–20 KB。z-netd 和 z-tlsd 各最多 128 條，再多就回 `error.busy`。
  - 換版收尾用 `drain`，反悔用 `undrain`。原本叫 `drain.cancel`，但 event 名稱照點分段比對，寫 `drain` 的轉移也會收到它，反悔會變成又一次收尾。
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
- **圖已補完**（2026-12-25）：主圖 `z-usbd`、每個插著的裝置一份 `z-usbdev`；主圖 `z-usbblkd`、每支隨身碟一份 `z-stick`。
  - 認裝置分成：等插穩 100 ms → 給位址 → 看是哪一種。失敗就重設那個孔再試，第 3 次還不行就關掉那個孔的電，不影響別的孔。
  - **集線器**也是一個裝置，它的每個孔照樣各開一份，最多 5 層。拔掉集線器，接在後面的一起收掉。
  - **號碼照孔的位置**（哪個孔、集線器第幾孔），z-usbd 重啟後不變。另外帶一個「第幾次插上」。
  - 換了一支隨身碟：先說 `usbdev.gone` 再說 `usbdev.found`。前一句漏聽時，次數不同也看得出來（`stick.replaced`）。
  - **可以同時插好幾支**，一支不支援或被拔掉，別的照常。
  - 只把那一個裝置的佇列給 z-usbblkd、z-inputd；拔掉時收走。所以就算漏聽「拔掉了」，下一次用就會失敗，發現它不在。
  - z-usbblkd、z-inputd 每 30 秒問一次有沒有新插的，漏聽最多慢 30 秒。

### 9.6 KPTI：不讓程式偷看核心記憶體（P15b）

2026-12-25 使用者決定提前。**為什麼**：有 Meltdown 漏洞的 CPU，使用者程式可能讀得到「頁表裡有、但權限不准讀」的內容。現在核心一直在每個程式的頁表裡，而且直接對映了全部的 RAM，等於別人的資料也可能被讀到。

- **做法**：每個位址空間多一份給使用者程式用的頁表，裡面只有進出核心一定要的幾頁（入口的程式碼、GDT／IDT／TSS、放暫存器的地方）。進核心時換成完整的那一份，回去時換回來。
- **有漏洞才開**：x86 看 CPU 自己的回報（`RDCL_NO`），AMD 不受影響；ARM64 只有少數型號要開。沒有漏洞就照舊，不變慢。
- **會變慢**：每次進出核心多換兩次頁表。用 PCID 給兩份頁表不同的編號，換的時候就不必清 TLB。變慢多少要在實機量；量到以前不寫數字。
- **和現在的程式衝突的地方**：進核心時暫存器直接存進執行緒的 TCB（階段一 §8.3），但那時 TCB 還看不到。要先存到入口的小頁，換好頁表再搬過去。
- **不能只靠 QEMU 測**：模擬器沒有這個漏洞，要用 MacBook Air 2014 確認。
- **擋不住的**：同類的其他漏洞（例如 Spectre、L1TF、MDS）要另外的做法，KASLR 也還在階段五。寫文件時不能說「擋住了所有偷看」。

### 9.7 出問題時通知管理者〔定〕（P16b）

2026-12-26 使用者決定：程式出問題時，線上通知管理者，由他決定要不要處理。

**自動修復照舊先做，不等人**。通知是告訴管理者發生了什麼，以及問自動修不好的要怎麼辦。

| 什麼事 | 通知 | 管理者可以選 |
|---|---|---|
| 服務當掉，重啟後正常 | 只記下來，不打擾；同一支一天超過 5 次才通知 | — |
| 30 秒內當掉太多次，z-init **放棄**了 | 馬上 | 再試一次、換回上一版、先不管 |
| z-init 換人、磁碟寫不進去、檔案系統壞了 | 馬上 | 看情況，例如重試、卸載 |
| 網路異常（§9.9） | 看嚴重程度 | 擋掉來源、斷開那支程式、先不管 |
| 可疑的程式，例如病毒、木馬（§9.8） | 馬上；已經先停住 | 移除、繼續用、讓 AI 看 |
| AI 提案，等同意（階段三 §5） | 馬上 | 同意、不同意 |
| 插上沒有驅動的裝置（階段三 §5） | 有登入的人在用就顯示在畫面，不往外送 | 讓 AI 寫、不用 |

**通知送到哪裡**，依序做：

1. **本機**：z-shell 的畫面跳一行，`notices` 列出全部。
2. **網頁**：用手機或別台電腦登入 `z-webd` 就看得到，可以直接處理。
3. **往外送**（預設關閉）：管理者填一個 HTTPS 網址，送到他用的通知服務，手機就會響。要連到外面，走 z-tlsd。

**規則**：

- 由新的服務 `z-noticed` 管：收通知、合併、存起來、送出去。它只能轉達管理者的決定，**自己不能重啟或改任何東西**；執行的是 z-init。
- **往外送的只有簡短的一句**，例如「z-netd 停了，要你決定」。不放日誌、檔名、使用者名稱，因為會經過別人的伺服器。
- **不能從通知直接同意**。點了要先登入，看到完整內容才能按；不然誰拿到那則通知都能按。
- 同一件事只通知一次，內容更新在同一則；一小時最多往外送 10 則，其他合成一則。
- 送不出去就留著，每分鐘再試。**網路本身壞掉時送不出去**，只有本機看得到。
- 沒有人處理就維持現狀：放棄的服務繼續停著，不會自己亂試。處理的當下再看一次狀況，已經好了就不做。
- 也收**使用者的要求**：`request <要什麼>` 送出，`requests` 看進度，管理者看得到全部、可以答覆。不用 AI 就能用；AI 的部分在階段三 §6.2。
- `z-noticed` 當掉不影響別人；沒處理的通知存在磁碟，重啟後還在。

圖還沒畫，P16 以前和 `z-webd` 一起補。

### 9.8 可疑的程式：病毒、木馬〔定〕（P16b）

2026-12-26 使用者決定：發現像病毒、木馬的程式，也通知管理者決定怎麼處理。

**第一道是權能，不是偵測**。程式只碰得到清單給它的東西：看不到別人的檔案，不能自己連網路，不能改系統，也不能偷偷裝另一支程式。木馬就算跑起來，也只拿得到管理者同意給它的那些。所以**加入程式時，要清楚列出它要什麼**（§4.5）。

**第二道是看行為**，照固定的規則，不靠病毒碼：

| 看到什麼 | 先做什麼 |
|---|---|
| 執行檔和加入時記下的 SHA-256 不一樣 | **不啟動** |
| 短時間改寫或刪掉大量檔案（像勒索病毒） | **停住它**，先不准寫檔 |
| 一直去碰沒有權限的東西 | 停住它 |
| 連到清單沒有寫的地方 | 本來就連不出去，記下來 |
| CPU、記憶體、網路用量突然和平常差很多 | 不停，只通知 |

- **先停住，再問管理者**。停住可以恢復，等人回答的時候也不會繼續弄壞東西。z-init、z-fsd 這類基本服務不自動停，只通知，不然系統會先被自己的防護弄停。
- **管理者選**：移除（留一份隔離，不能執行，方便查）、繼續用（這條規則之後不再擋它）、讓 AI 看。
- **讓 AI 看**（階段三 A4b）：陽、陰看行為紀錄和它要的權限，說明哪裡可疑，太極整理成一句話。只給意見，不能放行，也不能移除。程式裡的文字當成不可信的輸入，寫著「這支很安全」不算數。

**擋不住的，要說清楚**：

- **權限給太多的木馬**：管理者同意它讀 `/home` 又能連網路，它就能把檔案送出去。畫面要對這種組合特別提醒。
- **會做 DMA 的驅動**：沒有 IOMMU 時碰得到所有記憶體（§8.4）。
- **已經被改掉的檔案救不回來**。停得快只是少損失一點，還是要有備份。
- SHA-256 只查得出「和加入時不同」，不知道本來是不是好的；出貨版另有簽章（階段五）。
- 用行為判斷一定會有誤判和漏掉的，不能說「抓得到所有病毒」。

### 9.9 網路異常〔定〕（P16b）

2026-12-26 使用者決定：監測網路有沒有異常，詢問管理者要不要處理。

z-netd、z-tlsd、z-webd 本來就看得到這些，只要各自計數，交給 `z-noticed` 判斷，不另外開一支監聽的程式。

| 看到什麼 | 自動先做的 | 問管理者 |
|---|---|---|
| 有人一直試密碼 | 越試越慢，本來就有 | 擋掉這個來源嗎？ |
| 有人在掃連接埠，或大量亂送連線 | 超過上限的丟掉 | 擋掉這個來源嗎？ |
| 某支程式突然送出很多資料，或連到從沒連過的地方 | 不停，只通知；同時符合 §9.8 的才停住 | 斷開它、限制速度，還是正常？ |
| 憑證不對，可能有人冒充對方 | 不連，本來就是這樣 | 只能知道，**不提供「照樣連」** |
| 位址被別人搶走、閘道器的硬體位址突然變了 | 記下來 | 換過路由器嗎？不是的話先斷網 |
| 斷線、很慢、掉很多封包 | 照流程重連 | 5 分鐘沒好才通知（本機；接上後補送） |

- **管理者可以選**：擋掉來源（預設 24 小時，到期自動解除）、斷開或限制某支程式、關掉所有對外連線、先不管、以後這種不用通知。執行的是 z-init 和 z-netd，照樣要登入。
- **不會擋掉管理者自己**：正在用的那個連線要擋的話，先提醒。擋錯了，本機一定還能進來解除。
- **怎麼算異常**：固定的上限，加上和這支程式過去 7 天的平常量比。剛裝好的 7 天只用固定的上限，免得一直誤報。
- **只看數量和對象，不看內容**：哪支程式、對方位址和埠、多少資料、失敗幾次。紀錄留 7 天，只有管理者看得到。
- 讓 AI 看（階段三 A4b）：陽、陰說明像什麼情況、建議怎麼做，管理者同意才執行。
- **擋不住的**：加密的內容看不到；線路被大量資料塞滿時，要靠路由器或電信業者；只看得到這台電腦，看不到同一個網路上別的裝置。

### 9.10 把通知和決定存成案例〔定〕（P16b）

2026-12-26 使用者決定：從 P16b 起，每次通知和管理者的決定都存成案例，**只留在本機**，給階段三的 AI 學。這樣 AI 層開工時已經有教材。

| 存什麼 | 例子 |
|---|---|
| 發生什麼事、什麼時候 | 可疑程式：10 秒內改了 300 個檔 |
| 判斷用的數字 | 改檔的速度、平常量是多少、哪一條規則 |
| 管理者的決定 | 移除、繼續用、擋掉、這是正常的 |
| 後來怎麼樣 | 7 天內有沒有再發生、決定有沒有改 |

- 由 `z-noticed` 寫，格式和 event 一樣用 `.proto` 定義，放在只有管理者讀得到的地方，最多 1 萬筆或 1 年，舊的先刪。
- **不存內容**：沒有檔案內容、密碼、打過的字；檔名和使用者名稱換成編號。
- **沒有回答不算答案**，不能當成「同意」或「正常」拿去學。
- 看得到、刪得掉（單筆或全部），也可以整個關掉。不會自己送出去。
- **學出來的不能動固定的上限**：攻擊的人可以慢慢增加，讓系統以為那是正常的。

## 10. 核心要加的東西

盡量少。每一項都寫明為什麼使用者空間做不到。

| # | 方法 | 給誰 | 為什麼要核心做 |
|---|---|---|---|
| K1 | `Thread.ReadRegs(組)`／`WriteRegs(組, …)`，一次 6 個暫存器 | z-debugd | 暫存器在 TCB 裡 |
| K2 | `Thread.SetStep(開關)`；RISC-V 回 `BadOp` | z-debugd | 要特權旗標 |
| K3 ✅ | `Frame.GetPhys` → 實體位址 | 驅動、z-debugd | DMA 要實體位址；模擬器讀換過的圖也要（P3-5 提早做了） |
| K4 | `Frame.SyncCode`：改過的程式碼要讓 CPU 重新讀 | z-debugd | ARM 要特權設定，RISC-V 多核要通知別顆 |
| K5 | `IrqControl.GetMsi(格)` → 要寫進裝置的位址和值（x86） | z-init | 中斷向量由核心分配 |
| K6 ✅ | 核心日誌緩衝的 Frame（內容唯讀、控制頁可寫），放在 z-init 的固定格 | z-debugd | 日誌在核心裡 |
| K7 | 多核（§11） | — | — |
| K8 ✅ | `Power.Reboot`：先把日誌收尾再重開機。權能在 z-init 的第 7 格，不能複製也不能轉送 | z-init | 重開機要特權，日誌在核心裡 |
| K9 | `Thread.BindFpu(Frame)`：開啟浮點，狀態存在這一頁 | 建立執行緒的人 | 切換執行緒時要存取浮點暫存器 |

- 寫暫存器時核心要檢查：PC 在 `kUserTop` 以下，旗標只能改使用者可以改的位元。這是最容易出安全漏洞的地方，主機端測試要用隨機值打。
- 刪掉的：`module_manager`、`supervisor`。`bdm`、trace、命令信箱只留在開發版（§6.2）。`libs/scxml` 還留著跑 `kernel.scxml`。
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
| 執行中加入服務 | 權限寫得太多、名稱重複、裝置已有人用、形成圈、清單亂寫；每一步殺主 z-init 各一次 | 沒經同意拿到權限、殘留 |
| 新舊並存的換版 | 100 條連線進行中換版：一條都不能斷，舊版最後一定移除；新版當掉、舊版收尾時當掉、用的人當掉、每一步殺主 z-init 各一次 | 連線斷掉、舊版永遠留著 |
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

**分成兩段〔定〕**（2026-12-25 使用者決定）。前段做完就有一個在實機上能用的系統，先驗收一次，再做後段。**表格照做的順序排；編號沿用原來的，不代表先後。**

每支服務的狀態圖都已經畫好、驗過（2026-12-25），在 `docs/charts/`，清單見 `Zeton-階段二-服務流程圖.md`。做到那一步時照著寫；發現圖要改就寫進開發回報。

### 13.1 前段：在一台 PC 上能用

| 步 | 內容 | 完成的標準 |
|---|---|---|
| P0 ✅ 2026-12-24 | `services.xml` 的 `<send>`、`after`、服務之間直接的事件通道（`libs/service`、留在服務外面的頁 S7 已做） | 兩支測試服務用 `<send>` 互傳；殺掉一支，另一支收到 `peer.down`、`peer.up`，通道照用 |
| P1 ✅ 2026-12-24 | z-debugd：序列埠、核心日誌、trace 轉送、K6 | 模擬器面板看得到使用者空間服務的 state；殺掉 z-debugd，系統照常 |
| P2 ✅ 2026-12-25 | GDB、停點命令、K1、K2、K4；流程照 §5.2 的四張圖和新的 `z-service` | 真的 gdb 能停在 `z-demo` 的某一行並單步；SCXML 編輯器能停在某個 state；GDB 開著一分鐘、日誌超過一個環，連線不斷、z-debugd 沒有被重啟；停著時殺掉 z-debugd，服務會重啟、不會一直停著；gdb 不說再見就關掉，回得到文字模式 |
| P3 ✅ 2026-12-25 | 先換上 P3 的圖（`docs/charts/` 的 z-gfx、z-screen、z-taiji、z-agent、z-fix，和 `next/` 兩張）、文字頁和文字版的 state 清單（§9.1）；5 個模組搬出去、`bdm` 改成 `kernel.scxml` 用 `<invoke>` 叫起的子圖（§6.2）、重啟與診斷分開、K8 | 核心裡只剩 `kernel.scxml`；開發版的面板即時看得到開機流程，z-init 載入後 `bdm` 的子圖已經收掉；出貨版的 kernel.elf 裡找不到 `bdm`、trace、命令信箱；兩種版本都跑同一套測試；收日誌的 USB 映像仍會自己重開並存檔；換人畫時只有一邊在畫、看板的字不會不見；殺值班的 AI，另一支接手；提案換上去又當掉會退回；試用中弄死 z-init，接手的會試滿 30 秒，壞的照樣退回；殺 z-gfx 時 z-init 重啟它、值班的 z-yang 走完診斷流程；三支 AI 全死，系統照常 |
| P3b ✅ 2026-12-25 | event 帶的資料先定義、再產生程式（§4.2）；通道一筆改 96 bytes；現有的服務都改用 | 現有測試全過；兩支測試服務，一支用多一個欄位的新定義、一支用舊的，互送兩個方向都對；改掉舊欄位的型別、少寫 `fill()`、送沒列出來的 event，建置都會失敗；亂寫 `size` 和內容 20 萬次不會讀寫到外面 |
| P3c | 定義檔換成 `zeton/msg/*.proto`（§4.2）；C++ 寫成 `msg::disk::ready`；event 改名、換上 `next/` 的圖；服務編號從 1 算起 | `messages.xml` 拿掉後，產生的欄位位置和大小跟原來一樣，`messages.lock` 只有改了名的不同；官方 `protoc` 讀得過；不准用的寫法（`string`、`repeated`……）、跳號、超過 40 bytes 都建置失敗；`service=0` 一律當成沒說；兩種版本的測試全過 |
| P4 | z-shell（序列埠）；同一張圖跑好幾份和 `#_peer`（`Zeton-階段二-服務流程圖.md` §4，原本最晚 P5）；z-init 的管理端點和工作編號 | §7 不需要裝置的指令全部能用；日誌一直印時打字不會被切斷；長的命令按 Ctrl+C 停得下來；打錯命令會提示最像的；中文打得進去、退格不會剩半個字；命令做到一半殺 z-shell、z-debugd、主 z-init 各一次，都能再下命令；用 `gdb` 進出 100 次，z-shell 都會回來；沒有同意就不會執行危險的命令；測試用的一般人下管理者的命令會被拒絕 |
| P5 | z-devd、`libs/virtio`、z-blkd、z-fsd、K3、K5；服務換版（§4.4） | 讀寫中重設磁碟，開著的檔案不斷；磁碟換成另一顆時不會寫到新的那顆；`reload z-gfx` 用磁碟上的檔案換圖；讀取中殺 z-blkd，資料仍正確；`update z-gfx` 換成會當的版本，自動退回，別的服務重啟次數是 0 |
| P5b | 執行中加入、移除服務（§4.5）；記下執行檔的 SHA-256，不一樣就不啟動（§9.8） | 執行中加入一支清單裡沒有的測試服務，和現有服務互傳；不同意就什麼都沒變；會當的自動移除；加入、移除 1000 次用量不變；別的服務重啟次數是 0 |
| P6 | z-inputd、z-shell 上螢幕；在螢幕上看流程圖（§9.1） | virtio 和 PS/2 鍵盤同時能用，一個壞掉另一個照常；按著鍵時殺 z-inputd，不會有鍵卡住；不接序列埠也能操作；選一支服務，現在的 state 會亮，服務換 state 時跟著變 |
| P12 | FAT32 寫入，做完接著做掛載、卸載（§9.2） | 寫檔時在每個磁區各斷電一次：舊檔或新檔一定完整一份，開機不受影響；卸載後再掛載 1000 次內容不變；寫到一半抽掉磁碟，再接回來能掛載 |
| P13 | USB：`z-usbd`、`z-usbblkd`、USB 鍵盤 | QEMU 和實機都能從隨身碟讀寫、用 USB 鍵盤操作；讀寫中拔掉再插回來能恢復；同時插兩支隨身碟，拔一支另一支照常；快速換一支不會寫錯；接在集線器後面也能用；殺 z-usbd 1000 次沒有記憶體被寫壞 |
| P14a | 前段驗收、更新文件、量核心行數和指令數 | §1「前段做完的樣子」逐項有測試，三架構都過；**實機從 USB 開機**，只用鍵盤、螢幕和隨身碟就做得完：下指令、看流程圖、讀寫檔案、拔掉隨身碟再插回來 |

- **P3 做完先到實機測一次**，不等 P14a：✅ MacBook Air 2014 和 Acer TravelMate P214-54 都是 84 項全過（2026-12-25），MacBook Air 上的看板、中文清單、存回日誌也都正常。
- 前段的實機沒有網路，除錯靠螢幕和 loader 寫進隨身碟的日誌。
- P12 在 P13 前面：P13 要在隨身碟上寫檔。
- P4 和 P5 沒有互相依賴，可以平行做。

### 13.2 後段：網路、多核、換版不中斷、多人

| 步 | 內容 | 完成的標準 |
|---|---|---|
| P10 | 浮點和 SIMD（§9.5、K9） | 兩條執行緒同時算浮點、互相搶 CPU 一小時，結果和單獨跑相同；沒開的執行緒照舊故障；快速 IPC 指令數沒有明顯增加 |
| P9 | 多核 | 四顆 CPU 跑完全部測試；通道壓力測試一小時無錯 |
| P7 | z-nicd（每張卡一份）、z-netd、z-debugd 走網路（§5.6）、介面用 `<invoke>` 選（§5.7）；z-nicd 另外做實機那張網路卡 | 拔掉網路線會自動換回序列埠；DHCP 拿到位址、ping 得到、日誌送得出去；固定位址也能用；位址重複時不搶、看得到是誰；殺 z-nicd 1000 次沒有記憶體被寫壞；兩張卡時拔掉一張，新的連線改走另一張 |
| P7b | 用共用記憶體交接（§4.4）：z-blkd、z-nicd、z-netd、z-gfx、z-fsd | 每支換成同一版 1000 次：讀寫中的檔案內容正確、封包不多不少、畫面不閃、裝置沒有被重設；停頓時間有量測；交接的每一步各殺新版、舊版、主 z-init 一次 |
| P8 | z-tensor-pool | 測試服務連續傳 100 萬筆，內容正確、傳遞時沒有拷貝；殺任一方都收得回緩衝，它重啟後新拿的不會被收走 |
| P11 | TCP、DNS、TLS（`z-tlsd`） | 用 HTTPS 從真的網站抓 1 GB，雜湊正確；過期、名稱不符、不受信任的憑證都拒絕；中途切斷的下載標成不完整；連線 10,000 次後沒有殘留的連線；下載到一半換 z-tlsd，下載不中斷、之後舊版會移除；只有一張卡時換 z-netd、z-nicd 也不斷；隨機丟封包、亂改封包不會當 |
| P15 | 多人：z-userd、z-logind、每人自己的 z-shell、目錄和用量上限；要先完成 P6、P12 | `Zeton-多人使用設計.md` §10 |
| P15b | KPTI：使用者程式執行時看不到核心記憶體（§9.6） | 三架構的現有測試全過；x86 在使用者程式的頁表裡走一遍，只找得到進出核心要用的那幾頁；MacBook Air 2014 上用測試程式偷讀核心的固定字串，關掉時讀得到、打開時讀不到；量單程 IPC 的時間，開和關各一次 |
| P16 | 讓別人連進來：z-webd、網頁版終端機；要先完成 P11、P15 | 同上 |
| P16b | 通知管理者：`z-noticed`、`notices`、網頁上處理、往外送（§9.7） | 弄到一支服務被放棄，本機、網頁、外面的測試伺服器都收得到，在網頁按「再試一次」真的會重啟；沒登入按不了；測試用的程式大量改檔、改過內容的執行檔、一直碰沒有權限的東西，都會被停住並通知，正常複製一整個資料夾不會被停；從另一台掃連接埠、一直試密碼、讓一支程式突然大量送資料，都會通知，按「擋掉」真的擋住、到期會解除，平常下載不會誤報；每個決定都有一筆案例，沒回答的有標明，裡面找不到檔名、名稱和密碼，關掉就不再寫；往外送的內容裡沒有日誌和名稱；一直當掉的服務不會洗版；拔掉網路再接上會補送；殺 z-noticed，通知不會不見 |
| P14 | 後段驗收、更新文件、量核心行數和指令數（最後做） | §1「做完的樣子」逐項有測試；前段驗收的項目重跑一次仍全過 |

- P10 在 P9 前面，多核就不用再改一次切換執行緒的程式。
- P7b 在 P11 前面：P11 的完成標準有「下載到一半換 z-netd、z-nicd 也不斷」。
- P15b 一定在 P16 前面：開放給別人連進來以前要先擋住。它不依賴別的步驟，也可以提早。
- P8 只依賴 P0，P15 只依賴前段，順序可以往前調。
- 階段三的 AI 層要等後段（P7b、P8、P9、P10、P11）；步驟 A0 只要 P9、P10。

### 13.3 順序的理由

- P3 把模組搬出 `bdm` 時，建議順便把 `KernelRoot`、第一輪頁表、日誌環搬出 kernel 映像（`Zeton-系統熱更新設計.md` §3 的 F1–F6）。之後再搬，要重新檢查的程式更多。
- z-debugd 在最前面，後面每一步出錯都靠它查（和階段一 S2 的理由相同）。
- 搬模組（P3）在驅動之前，驅動就不用在舊的 `bdm` 環境裡寫一次、再搬一次。
- `netlog`（§5.6）不屬於任何一步：它在核心裡、不靠服務，知道實機的網路卡型號就可以先做。
- P3b、P3c 在 P4 之前：現在互送 event 的服務還少，P5 以後會多十幾支，那時再改通道格式要動的程式更多。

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
| 10 | 幾個人用？ | **多人**（2026-12-25）：輪流用、同時從網路用、共用 AI 都要。P4 留位置，P15、P16 做 | 現在 z-shell 和檔案都還沒寫，之後再改要重寫 |
| 18 | 通知和決定要不要存下來給 AI 學？ | **要，存成案例，只留在本機**（2026-12-26，§9.10） | AI 層開工時就有教材 |
| 17 | 要不要監測網路異常？ | **要，詢問管理者要不要處理**（2026-12-26，§9.9）；只看數量和對象，不看內容 | 看得出有人在試密碼、或程式偷偷送資料 |
| 16 | 遇到像病毒、木馬的程式？ | **先停住，再通知管理者決定**（2026-12-26，§9.8） | 停住可以恢復；等人的時候不會繼續弄壞東西 |
| 15 | 程式出問題要不要通知管理者？ | **要，線上通知，由他決定要不要處理**（2026-12-26，P16b、§9.7）；自動修復照舊先做 | 人不在電腦前也能決定 |
| 12 | KPTI 放在哪裡？ | **提前到 P16 之前**（P15b，2026-12-25；原本在階段五） | P16 會讓別人連進來，有漏洞的 CPU 上程式可能偷看得到核心記憶體 |
| 14 | event 怎麼取名？ | **前綴是送出它的那張圖的 class**，不加 `z-`（2026-12-25，P3c） | 別張圖用到時，一看就知道從哪裡來 |
| 13 | event 的定義檔用什麼格式？ | **proto3 的 `.proto`**（2026-12-25，P3c）；傳送的格式不變 | 大家都認識，官方工具讀得懂；現在用到的服務還少，換最省事 |
| 11 | 階段二要不要拆？ | **拆成前段、後段**（2026-12-25），各自驗收（§13） | 剩 16 步，太久看不到一個做完的東西；前段做完就能在實機上用 |
| 9 | 執行中能不能加入新服務？ | **本階段做**（P5b，§4.5），權限要使用者同意 | 不然第一次加入新的格式或驅動就要重開機 |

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
