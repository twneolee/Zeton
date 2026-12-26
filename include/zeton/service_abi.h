// Zeton — z-init 和它啟動的服務之間的約定（設計：階段一 §10.2、§10.3、§10.7，階段二 §4.2）
// 兩邊都把對方當成可能壞掉：讀共享頁時先抄出來再檢查。改了格式要加版本，版本不合的服務不會啟動。
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <zeton/message.h>

namespace zeton::svc {

// 服務編號：event、Boot.id、除錯的呼叫、trace 的圖編號、面板看到的都是同一個號碼，從 1 算起；0 是「沒說」。
// 程式裡的陣列從 0 放，只在進出的地方用這兩個換算
constexpr uint8_t number_of_index(uint32_t index) { return uint8_t(index + 1); }
constexpr int index_of_number(uint64_t number, uint32_t count) { return number >= 1 && number <= count ? int(number) - 1 : -1; } // -1 = 沒說，或沒有這支

constexpr uint32_t kAbiVersion = 10;    // 這個檔案＋zeton/abi.h。2：服務之間直接的通道、3：飛行紀錄、4：好幾個停點、除錯的呼叫、5：Status::last、6：服務編號從 1 算起、7：終端機、管理的呼叫、8：64 支服務、9：Boot::pane、鍵盤的終端機、10：Status::copy、#_parent 帶第幾個 invoke
constexpr uint32_t kMaxServices = 64;
constexpr uint32_t kRingVersion = 2;   // EventRing

// ---- 服務的位址空間：每支都一樣。直譯器在 scxml::kSharedBase ----
constexpr uint64_t kBootVa = 0x100000;    // Boot，唯讀
constexpr uint64_t kStatusVa = 0x101000;  // Status，服務寫
constexpr uint64_t kDebugVa = 0x102000;   // Debug，唯讀
constexpr uint64_t kInVa = 0x103000;      // EventRing：z-init → 服務
constexpr uint64_t kOutVa = 0x104000;     // EventRing：服務 → z-init
constexpr uint64_t kChartVa = 0x110000;   // 替換用的狀態圖，唯讀（Boot::chart_size = 0 就沒有）
constexpr uint64_t kChartMax = 0x40000;
constexpr uint64_t kPeerVa = 0x160000;    // 第 k 個往來對象：+ k × 0x2000 是對方送來的 EventRing，再 + 0x1000 是送過去的
constexpr uint32_t kMaxPeers = 8;
constexpr uint64_t kFlightVa = 0x170000;  // Flight，服務寫、z-debugd 讀
constexpr uint32_t kFlightPages = 4;
// 只有 z-debugd 有（services.xml 的 <need console trace klog>）
constexpr uint64_t kDebugDirVa = 0x180000, kKlogVa = 0x181000, kConsoleVa = 0x18E000, kTraceVa = 0x18F000;
constexpr uint64_t kAllStatusVa = 0x51000000;  // + 服務編號 × 0x1000：大家的狀態頁，唯讀
constexpr uint64_t kAllFlightVa = 0x51100000;  // + 服務編號 × 0x4000：大家的飛行紀錄，唯讀
constexpr uint64_t kAllMessagesVa = 0x51050000; // + 服務編號 × kMessagesRoom：大家會送的 event（zeton/message_table.h），唯讀，只有開發版
constexpr uint64_t kAllDebugVa = 0x51200000;  // + 服務編號 × 0x1000：大家的除錯設定頁，可寫
constexpr uint64_t kWindowVa = 0x1F0000;     // 看目標記憶體的窗口，一格一頁
constexpr uint32_t kWindows = 2;
constexpr uint64_t kStageVa = 0x50200000;    // 要換上的狀態圖先放這裡，可寫
constexpr uint32_t kStagePages = 8;
// 只有 z-gfx 有（<need screen>）：畫面、文字頁和 states.tbl，在堆疊上面
constexpr uint32_t kScenePages = 4;
constexpr uint64_t kSceneVa = 0x50020000; // Scene，唯讀（<need scene>）
constexpr uint64_t kTermVa = 0x50030000;  // Term：第 k 個往來對象是終端機、或接我的終端機的（Peer::term），+ k × 0x1000
constexpr uint64_t kManageVa = 0x50040000; // Manage（<manage>）
constexpr uint64_t kPaneVa = 0x50018000;   // 螢幕下半的文字頁：<need pane> 的寫，z-gfx 讀
constexpr uint64_t kPictureVa = 0x50080000, kChartsVa = 0x500A0000, kLayoutVa = 0x501E0000; // 圖形頁（picture::Side × 2，<need states> 的寫、z-gfx 讀）；charts.tbl；第 k 塊原檔的 .layout，+ k × 0x4000
constexpr uint64_t kInitStatusVa = 0x51040000; // InitStatus，唯讀（<need states>）；大家的狀態頁在 kAllStatusVa
constexpr uint64_t kScreenVa = 0x50000000, kTextVa = 0x50010000, kStatesVa = 0x50100000, kFbVa = 0x52000000;
// <call>：每一對（誰叫誰）共用一個窗口：第一頁是請求和回覆的內容（zeton/rpc/*.proto），後面是資料
constexpr uint32_t kMaxCalls = 4, kMaxClients = 8, kCallPages = 16;
constexpr uint32_t kCallData = (kCallPages - 1) * 4096;          // 一次最多搬幾個 byte
constexpr uint64_t kServeVa = 0x57000000, kCallVa = 0x57100000;  // + 第幾個 × kCallPages 頁
constexpr uint64_t kImageMin = 0x400000, kStackTop = 0x40000000, kStackPages = 8; // 堆疊下面那頁不對映

// ---- 服務自己的權能表（128 格）----
constexpr unsigned kSlotBits = 7;
constexpr uint32_t kSlotInit = 1;         // z-init 的端點（只能送；badge 是 z-init 蓋的，改不了）
constexpr uint32_t kSlotNote = 2;         // 自己的 Notification（只能收）
constexpr uint32_t kSlotInitNote = 3;     // 叫醒 z-init（只能送）
constexpr uint32_t kSlotThread = 4;       // 自己這條執行緒
constexpr uint32_t kSlotPeerNote = 5;     // 叫醒第 k 個往來對象（只能送）：5–12
constexpr uint32_t kSlotConsole = 13;      // z-debugd：序列埠的 I/O port（x86）
constexpr uint32_t kSlotConsoleIrq = 14;  // z-debugd：主控台的中斷線，只用來 Ack
constexpr uint32_t kSlotIrq = 14;         // 驅動：裝置的中斷，只用來 Ack（和上面同一格：沒有一支同時是兩種）
// 請求和回覆（services.xml 的 <call to="…"/>）
constexpr uint32_t kSlotServe = 16;       // 別人叫我的端點（只能收）；沒有人會叫就沒有
constexpr uint32_t kSlotCall = 17;        // 我可以叫的第 k 支（只能送）：17–20
constexpr uint32_t kSlotPs2Data = 21, kSlotPs2Command = 22, kSlotPs2Irq = 23; // <need ps2>：port 0x60、0x64、IRQ 1
constexpr uint32_t kSlotReply = 24;       // 等一下才回覆的：24–39
constexpr uint32_t kSlotFree = 40;        // 這格起自己用
constexpr uint32_t kSlotTarget = 64;      // z-debugd：+ 服務編號，那支服務的執行緒（DebugOp::Attach 給的，它重啟後要再要一次）

// 自己的 Notification 上的位元：1 = z-init、2 = 往來對象
constexpr uint64_t kBitTimer = 4, kBitConsole = 8, kBitDevice = 16;

// 對 kSlotInit 做 Call 的 label
constexpr uint32_t kCallReady = 1;        // MR1 = kAbiVersion、MR2 = kRingVersion、MR3 = 直譯器介面版本。回覆 label 0 = 可以開始

// 只有 <need debug="1"> 的服務能用。MR1 = DebugOp | 服務編號 << 8，MR2 起是參數。回覆 label 0 = 做了。
// 停住、繼續、重啟不在這裡：那些是 event，經過兩邊的圖（RingOp::ToInit）
constexpr uint32_t kCallDebug = 2;
enum class DebugOp : uint8_t {
    Attach = 1,       // 把它的執行緒給我（kSlotTarget + 編號 − 1）。沒在跑、也沒停著：失敗
    Page,             // MR2 = 位址、MR3 = 第幾格窗口、MR4 = 1 要能寫 → 對映在 kWindowVa
    Sync,             // MR2 = 第幾格窗口：那一頁的程式改過了
    Event,            // MR2–MR7 = 事件名稱：送給它的主圖
    Reload,           // MR2 = 幾個 byte（在 kStageVa）：換成這張狀態圖，重啟它。回覆 MR1 = 新的原文的實體位址。失敗：讀不懂、名稱不同、太大，舊的照用
    Text,             // 它內建的圖現在在哪裡：回覆 MR1 = 原文的實體位址、MR2 = 幾個 byte。換過版的和開機時的不一樣
};
// z-init → z-debugd：service.fault、service.trap、service.held、service.up、service.gone（service.proto）
// z-debugd → z-init（ToInit）：target.hold、target.resume、target.done、cmd.restart（target.proto、cmd.proto）。圖在 z-service.scxml、z-target.scxml

// ---- 終端機（階段二 §7）：送字的那支（z-debugd，以後還有 z-inputd）和接的那支（z-shell）共用一頁。字不經過圖 ----
struct Term {
    volatile uint32_t in_head, in_tail;   // 按鍵：送字的寫 head、接的寫 tail
    volatile uint32_t out_head, out_tail; // 要印的字：接的寫 head、送字的寫 tail
    volatile uint32_t line_seq;           // 奇數 = 正在改
    volatile uint32_t line_len;
    volatile uint32_t shows_log;          // 送字的寫：1 = 日誌本來就會印在這個終端機上（序列埠）
    volatile uint32_t input_only;         // 送字的寫：1 = 它只有輸入（鍵盤），要印的字由接的那支自己畫到螢幕上
    volatile char line[232];              // 正在打的那一行（含提示字）：送字的那支要印別的東西時，清掉、印完再畫回來
    volatile uint8_t in[256], out[2048];
};
static_assert(sizeof(Term) <= 4096);
template <uint32_t N> uint32_t term_put(volatile uint8_t (&ring)[N], volatile uint32_t& head, const volatile uint32_t& tail, const char* s, uint32_t n) { // 放進去幾個；滿了就停
    uint32_t h = head, k = 0;
    if (h - tail > N) h = tail; // 對方寫壞了
    for (; k < n && h - tail < N; ++k, ++h) ring[h % N] = uint8_t(s[k]);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    head = h;
    return k;
}
template <uint32_t N> int term_get(const volatile uint8_t (&ring)[N], const volatile uint32_t& head, volatile uint32_t& tail) { // -1 = 沒有
    const uint32_t h = head, t = tail;
    if (h - t > N) tail = h;
    if (h == t || h - t > N) return -1;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    const int c = ring[t % N];
    tail = t + 1;
    return c;
}

// ---- 管理（階段二 §7）：services.xml 有 <manage user="…"/> 的服務才能叫。是誰由 z-init 看 badge 決定，不是呼叫的人說的 ----
// MR1 = ManageOp | kManageCheck、MR2 = 數字（工作編號、日誌位置、同意的檢查碼）；名稱寫在 Manage::arg，空白分隔。
// 回覆 MR1 = ManageResult、MR2 = Manage::text 有幾個字、MR3 = 數字
constexpr uint32_t kCallManage = 3;
constexpr uint32_t kManageCheck = 0x100;  // 只檢查能不能做、要不要先問，不做
enum class ManageOp : uint8_t { Ps = 1, State, Send, Kill, Restart, Gdb, Log, Job, Cancel, Devices,
    Stage,     // 交檔案：arg = 服務 種類（elf、map、chart），MR2 = 從第幾個 byte | 幾個 << 32，內容在 text。從 0 開始就是重新交
    Reload, Update, Rollback,
    Add, Remove, // Add：檔案先用 Stage 交，服務寫「+」
    Chart };     // 看流程圖：這個名稱是第幾號（空的 = 最近當掉的，沒有就是 z-init）。MR2 = kChartNext／kChartBack | 編號：它的下一支、上一支；kChartThis | 編號：就是它。
                 // 回覆 MR3 = 編號 | 有幾份圖 << 8 | 現在畫的從第幾行開始 << 16
enum class ManageResult : uint8_t {
    Ok,        // 做了；text 是結果
    Confirm,   // 要先問：text 說會影響什麼，MR3 = 檢查碼，同意以後放在 MR2 再叫一次
    Started,   // 要做一陣子：MR3 = 工作編號
    Running, Done, Failed, // Job、Cancel：工作現在怎樣
    Absent, Busy, Denied, BadArgs, NoJob, Changed, // text 是原因。Changed：和同意的時候不一樣了，要重問
};
constexpr uint64_t kChartNext = 1 << 8, kChartBack = 2 << 8, kChartThis = 3 << 8;
constexpr uint8_t kInitNumber = 255; // z-init 自己：不在清單上，看流程圖時當成第 255 支
struct Manage { char arg[256]; char text[3840]; };
static_assert(sizeof(Manage) == 4096);

struct ScreenInfo {                       // kScreenVa，唯讀。fb_size = 0：這台沒有畫面給它用
    uint64_t fb_size, fb_offset;          // 第一個點在 kFbVa + fb_offset
    uint32_t width, height, stride, format;
    uint64_t states_size;                 // states.tbl，0 = 沒有
};
// 現場頁（階段二 §6.1）：每支服務最後一次當掉的樣子。z-init 重啟它之前寫，AI 三支（<need scene>）只能讀
struct Scene {
    struct Entry {
        volatile uint32_t faults;             // 總共當掉幾次
        volatile uint32_t same_state;         // 連續幾次停在同一個 state
        volatile uint32_t generation, kind;   // 第幾代、abi::FaultKind（0 = 沒有反應、通道壞了這一類）
        volatile uint32_t chart_from;         // 那時用的圖：0 = 內建、1 = 換過的
        uint32_t _pad;
        volatile uint64_t pc, addr;
        volatile char name[32], state[64], event[48], where[56];
    } e[kMaxServices];
};
static_assert(sizeof(Scene) <= kScenePages * 4096);
struct Boot {
    uint64_t magic;                       // kBootMagic
    uint32_t abi, id;                     // id：服務編號，從 1 算起
    uint32_t generation;                  // 第幾次啟動
    uint32_t invoked;                     // 1 = 被別的服務用 <invoke> 叫起來的，有 #_parent
    uint64_t clock_hz, chart_size;
    char name[32];
    uint32_t peer_count, manage;          // manage：1 = 可以用 kCallManage
    struct Peer {                         // 清單上和它有往來的服務
        char name[32];
        uint32_t id;                      // 服務編號
        uint8_t in, out;                  // 有沒有對方送來的、送過去的通道
        uint8_t term, _pad;               // 1：它接我的終端機（圖上的 #_terminal）；2：它是一個終端機，由我接。兩邊共用 kTermVa 那一頁
    } peer[kMaxPeers];
    uint32_t pane, _pad;                  // pane：1 = 有螢幕下半的文字頁（kPaneVa）
    uint32_t call_count, client_count;
    struct Call { char name[32]; } call[kMaxCalls];                   // 我可以叫的
    struct Client { char name[32]; uint32_t id, _pad; } client[kMaxClients]; // 可以叫我的
};
static_assert(sizeof(Boot) <= 4096);
constexpr uint64_t kBootMagic = 0x544F4F425F43565Aull; // "ZVC_BOOT"

// 服務目前在哪裡：直譯器每走一步就更新，寫服務的人不用管。服務死了這一頁還在，但只當線索——壞掉的程式可能寫壞它
enum class Stop : uint32_t { None = 0, Event, Exit, Transition, Enter, Exec }; // 五個停點
struct Status {
    uint64_t magic;                       // kStatusMagic；服務準備好才寫
    uint64_t configuration;               // 主圖目前的 state 集合（位元 = state 編號）
    uint64_t beats;                       // 主迴圈跑了幾圈
    uint32_t events, transitions;
    Stop stopped;                         // 停在哪一種停點
    uint32_t chart_from;                  // 0 = 內建、1 = 替換的
    uint32_t finished;                    // 主圖走到頂層 <final>
    char state[64];                       // 目前最內層的 state 名稱
    char event[48];                       // 正在處理的事件；空的 = 沒有
    char note[96];                        // 給人看的一句話，例如為什麼退回內建的圖
    char last[48];                        // 最後一個處理完的事件
    // 這支程式同時在跑的每一份圖：第 0 筆是主圖，其他是子圖（zt::open、<invoke type="scxml">）。放不下的不列，copies 照實說
    static constexpr uint32_t kMaxCopies = 16;
    uint32_t copies, _pad;
    struct Copy {
        uint64_t sum;                     // 原文的檢查碼（flow::sum）
        char chart[32], state[32];        // 圖的名稱、現在最內層的 state；空的 = 這一格現在沒有在跑
    } copy[kMaxCopies];
    char names[1536];                     // 主圖所有的 state，照圖上的順序：一個字 '0' + 包在幾層裡面、名稱、0；最後多一個 0。放不下的不列
    uint64_t progress;                    // 做到哪裡（zt::progress）：意思由這支服務和 z-init 約定。z-gfx：畫到文字頁第幾次改變
};
// z-init 自己的圖，寫法和服務的一樣。life：每支服務那一份 z-service 在哪個 state
enum class NoScreen : uint32_t { Fine, Absent, Logging };
struct InitStatus {
    Status st;
    uint64_t life_sum;
    char life[kMaxServices][20], name[kMaxServices][24]; // name：第幾號服務叫什麼
    uint32_t width, height;               // 圖可以畫多大，點
    NoScreen why;
    uint32_t charts_size, layouts;        // charts.tbl 幾個 byte；layouts：哪幾塊原檔帶著 .layout（位元）
};
constexpr uint64_t kStatusMagic = 0x544154535F43565Aull; // "ZVC_STAT"

static_assert(sizeof(Status) <= 4096 && sizeof(InitStatus) <= 2 * 4096);
// z-init、z-debugd 寫，服務唯讀
constexpr uint32_t kMaxStops = 16;
struct StopAt {
    Stop kind;                            // 停在哪一種；None = 沒用到這一格
    char name[60];                        // 空的 = 每一個；Event 比事件名稱，其他比 state 名稱（Exec 不比）
};
struct Debug {
    volatile uint32_t enabled;            // 0 = 都不停
    uint32_t _pad;
    StopAt stop[kMaxStops];
    // 往來對象現在在不在：第幾代 × 2 + 在。變了才有事件（peer.up.<名稱>、peer.down.<名稱>）。
    // 寫「現在怎樣」而不是送事件：佇列滿了不會漏，z-init 換人接手重寫一次也沒關係
    volatile uint32_t peers[kMaxPeers];
    volatile uint32_t clients[kMaxClients]; // 可以叫我的那幾支，寫法一樣。變了就要放掉它拿著的東西
    volatile uint32_t calls[kMaxCalls];     // 我可以叫的那幾支：不在就不要叫，會等到它回來
};

// ---- 事件通道：一頁，一個寫的人、一個讀的人 ----
enum class RingOp : uint8_t {
    Event = 0,        // z-init → 服務：外部事件
    InvokeDone,       // z-init → 服務：數字 = 哪一個 invoke
    InvokeError,
    ToParent,         // 服務 → z-init：<send target="#_parent">
    ToChild,          // <send target="#_<id>">，child = 哪一個 invoke
    Invoke,           // 請啟動 name 這支服務，數字 = 自己取的編號
    Cancel,           // 數字 = 編號
    Done,             // 主圖結束了
    Broken,           // 服務 → z-init：往來對象（數字 = 服務編號）那條通道被寫壞，已經丟掉裡面的東西
    ToInit,           // <send target="#z-init">、z-debugd 的 <send target="#_init">
};
// 結果類的名稱只有自己和框架能送：別的服務送來的一律丟掉，不然可以假冒「對方死了」「這一步做完了」。
// peer、error、done，和它們後面加點的（peer.down、error.x）；done2、errors 這種不算
inline bool reserved(const char* n) {
    static const char* const names[] = {"peer", "error", "done"};
    for (const char* p : names) {
        const char* a = n;
        for (; *p && *a == *p; ++a, ++p) {}
        if (!*p && (!*a || *a == '.')) return true;
    }
    return false;
}
struct EventRing {
    static constexpr uint32_t kEntries = 32;
    volatile uint32_t head;               // 寫的人更新（一直往上加）
    volatile uint32_t dropped;            // 滿了丟掉幾個
    uint8_t _p0[56];
    volatile uint32_t tail;               // 讀的人更新
    uint8_t _p1[60];
    struct Entry {
        uint32_t seq;
        uint8_t len, size;                // 名稱多長、內容幾 bytes
        RingOp op;
        uint8_t child;                    // ToChild：哪一個 invoke。z-init → 服務的 Event：是叫起的那支送的，第幾個 invoke + 1；0 = 不是
        char name[48];                    // 最長 47
        uint8_t body[kBodyMax];           // Event：照 msg/*.proto 的欄位；其他的 op：一個 uint64_t（number_of）
    } e[kEntries];
};
static_assert(sizeof(EventRing::Entry) == 96 && offsetof(EventRing::Entry, body) % 8 == 0 && sizeof(EventRing) <= 4096);

inline void fence() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

// Event 以外的 op 只帶一個數字
inline Body number(uint64_t v) {
    Body o;
    o.size = 8;
    for (uint32_t i = 0; i < 8; ++i) o.b[i] = uint8_t(v >> (8 * i));
    return o;
}
inline uint64_t number_of(const EventRing::Entry& e) {
    uint64_t v = 0;
    for (uint32_t i = 0; i < 8; ++i) v |= uint64_t(e.body[i]) << (8 * i);
    return v;
}
inline Body body_of(const EventRing::Entry& e) { // pop 檢查過的
    Body o;
    o.size = e.size;
    for (uint32_t i = 0; i < e.size; ++i) o.b[i] = e.body[i];
    return o;
}

// 滿了就丟，不等。false = 沒放進去
inline bool push(EventRing& r, RingOp op, const Body& body, const char* name, uint8_t child = 0) {
    const uint32_t h = r.head;
    if (h - r.tail >= EventRing::kEntries) { r.dropped = r.dropped + 1; return false; }
    fence();
    auto& e = r.e[h % EventRing::kEntries];
    uint32_t n = 0;
    for (; name && name[n] && n < sizeof(e.name) - 1; ++n) e.name[n] = name[n];
    for (uint32_t i = n; i < sizeof(e.name); ++i) e.name[i] = 0;
    if (name && name[n]) return false; // 太長：不送半截的
    for (uint32_t i = 0; i < kBodyMax; ++i) e.body[i] = i < body.size ? body.b[i] : 0;
    e.size = body.size;
    e.seq = h;
    e.op = op;
    e.child = child;
    e.len = uint8_t(n);
    fence();
    r.head = h + 1;
    return true;
}
enum class Pop : uint8_t { Empty, Ok, Broken };
// 先整筆抄出來再檢查：對方可能正在亂寫
inline Pop pop(EventRing& r, EventRing::Entry& out) {
    const uint32_t t = r.tail, waiting = r.head - t;
    if (!waiting) return Pop::Empty;
    if (waiting > EventRing::kEntries) return Pop::Broken;
    fence();
    const auto* s = reinterpret_cast<const volatile uint8_t*>(&r.e[t % EventRing::kEntries]);
    auto* d = reinterpret_cast<uint8_t*>(&out);
    for (uint32_t i = 0; i < sizeof out; ++i) d[i] = s[i];
    fence();
    r.tail = t + 1; // 先取走再處理：會讓收的人當掉的事件，重啟後不會再收到一次
    if (out.seq != t || out.len >= sizeof(out.name) || out.name[out.len] || out.size > kBodyMax) return Pop::Broken;
    for (uint32_t i = out.size; i < kBodyMax; ++i) out.body[i] = 0; // 對方沒說的欄位是 0
    return Pop::Ok;
}

// 讀的人發現通道壞了：丟掉裡面全部的東西，從寫的人現在的位置接著用
inline void skip_all(EventRing& r) { r.tail = r.head; fence(); }

// ---- 飛行紀錄（階段二 §5.4）：一個一直往前寫的環，讀的人自己記位置，落後太多就會被蓋掉 ----
// 服務自己寫的，壞掉的程式可能寫壞它：讀的人每一筆都要檢查
struct FlightRec {                    // 後面接 len 個 byte 的名稱，補到 8 的倍數；再接 size 個 byte 的內容（只有 event），也補到 8 的倍數
    uint8_t type;                     // kFlightStart，或 scxml::Trace 的值（2–7）
    uint8_t chart, len, size;         // chart：0 = 主圖，其他是子圖
    uint16_t a, b;                    // 意思和 scxml::Hooks::trace 相同；Start：a = 1 用替換的圖；Event：b = 誰送的（服務編號），0 = 自己、z-init 或不知道
    uint64_t time;
};
static_assert(sizeof(FlightRec) == 16);
constexpr uint8_t kFlightStart = 1;   // 一張圖載入好、還沒開始跑
struct Flight {
    static constexpr uint32_t kBytes = kFlightPages * 4096 - 64;
    volatile uint64_t reserve;        // 正要寫到哪裡：先更新它才動內容，所以讀的人看得出讀到的有沒有被蓋掉
    volatile uint64_t head;           // 寫好到哪裡
    uint8_t _pad[48];
    uint8_t data[kBytes];
};
static_assert(sizeof(Flight) == kFlightPages * 4096 && Flight::kBytes % 8 == 0);

// z-init 寫給 z-debugd 的：有哪些服務、圖的原文在哪裡
struct DebugDir {
    uint64_t magic;                   // kDirMagic
    uint32_t count, trace;            // trace：1 = kTraceVa 有 trace 裝置
    uint32_t console_kind, console_irq; // ConsoleKind，0 = 沒有序列埠
    uint64_t console_base;            // I/O port，或暫存器在 kConsoleVa 那一頁裡的位移
    struct Entry {
        char name[32];
        uint64_t text[2];             // 原文的實體位址：0 = 內建、1 = 替換的；沒有是 0
        uint32_t size[2];
    } e[kMaxServices];
};
static_assert(sizeof(DebugDir) <= 4096);
constexpr uint64_t kDirMagic = 0x5249445F4755425Aull;    // "ZBUG_DIR"

// ---- 服務說明：ELF 的 section .zeton.service。啟動以前就看得出能不能用 ----
struct ServiceInfo {
    uint64_t magic;                       // kInfoMagic
    uint32_t abi, ring, interpreter, _pad;
    char name[32], version[16];
};
constexpr uint64_t kInfoMagic = 0x4F464E495F43565Aull;   // "ZVC_INFO"

} // namespace zeton::svc
