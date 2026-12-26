// Zeton z-init — 使用者空間的第一支程式：啟動、監督、重啟所有服務（設計：階段一 §10）
//
//   main.cpp       進入點、開機、備援的看守
//   init.cpp       class init：角色，z-init.scxml（主／備、接手）
//   service.cpp    class service：一支服務的一生，z-service.scxml，每支服務一個物件
//   selftest.cpp   核心功能的自我檢查
//   space.cpp      位址空間：對映、載入 ELF、共用的直譯器
//   table.cpp      服務清單（services.xml）和服務表（檢查碼、「準備／完成」）
//   services.cpp   啟動、停止、故障、重啟、<invoke>、主迴圈
//   instance.cpp   另一隻 z-init：建立、回收
//   board.cpp      螢幕看板：寫什麼
//   links.cpp      誰和誰有往來、用第幾格
//   calls.cpp      <call>：端點和窗口
//   devices.cpp    裝置、驅動
//   update.cpp     class update：服務換版，z-update.scxml；換上去、加進來的原檔
//   add.cpp        class add：執行中加入、移除服務，z-add.scxml
//   screen.cpp     class screen：畫面歸誰，z-screen.scxml
//   fix.cpp        class fix：AI 的修正提案，z-fix.scxml
//   manage.cpp     管理端點：z-shell 的命令，權限和工作在這裡
//   accept.cpp     驗收：開機時真的弄壞、修好一輪
//
// 有兩隻，主的在監督，備的在看著主的。兩隻共用同一張權能表，所以主的做出來的東西備的都拿得到；
// 位址空間各自獨立。因此**誰用哪一格是固定的**，不靠任何記在記憶體裡的東西（那可能已經被寫壞）。
#pragma once
#include <stddef.h>
#include <zeton/fill.h>
#include <zeton/scxml/api.h>
#include <zeton/device.h>
#include <zeton/service_abi.h>
#include <zeton/state_action.h>
#include <zeton/statemap.h>
#include <zeton/sys.h>
#include "../../libs/sha256/sha256.h"

extern "C" void* memset(void* d, int c, size_t n);
extern "C" void* memcpy(void* d, const void* s, size_t n);

namespace zeton::zi {
using namespace zeton::sys;
using abi::InitInfo, abi::FileInfo, abi::ThreadState;

constexpr uint8_t R = abi::kRead, W = abi::kWrite, X = abi::kExec, G = abi::kGrant;
constexpr uint64_t kPage = 4096;
constexpr uint32_t kSelf = abi::kSlotCNode;
constexpr int kMaxServices = 64;
static_assert(kMaxServices == int(svc::kMaxServices));

// ---- 權能格（65536 格，用到 36864）：800 以前是核心給的（Untyped）和自我檢查用的，1024–4095 是開機檔，4096 起是核心日誌、序列埠 ----
constexpr uint32_t kSharedUt = 800;       // 4 MB：下面這些東西的記憶體，不屬於任何一隻 z-init
constexpr uint32_t kEp = 801;             // 主的在這裡收：服務的請求、故障
constexpr uint32_t kNote = 802;           // 主的訊號：計時器、主控台、服務有事
constexpr uint32_t kPeerEp = 803;         // 備的在這裡收：主的故障
constexpr uint32_t kPeerNote = 804;       // 備的計時器
constexpr uint32_t kIrq = 805;            // 主控台的中斷線
constexpr uint32_t kSpareThread = 807;    // 第 0 隻以後用的執行緒物件（見 instance.cpp）
constexpr uint32_t kLib = 808, kLibPages = 8;    // 共用的直譯器
constexpr uint32_t kBoard = 816, kBoardPages = 3;    // 看板的文字頁和日誌（board.cpp）
constexpr uint32_t kPane = kBoard + kBoardPages, kPanePages = kBoardPages; // 螢幕下半的文字頁（<need pane> 的服務寫）
constexpr uint32_t kPs2Irq = 829;         // PS/2 鍵盤的中斷線（IRQ 1）
constexpr uint32_t kFbFrames = 16;        // 畫面最多幾格，2 MB 一格
constexpr uint32_t kDevicePages = 830, kDevicePageCount = 11; // 裝置表 6 頁、切裝置記憶體的紀錄 4 頁、z-devd 回報用的 1 頁（devices.cpp）
// 裝置的實體位址：要哪一頁才從 Untyped 一路對半切出來（devices.cpp）。第 i 筆紀錄用這兩段的第 i 格
constexpr uint32_t kMaxSplits = 680;
constexpr uint32_t kDeviceSplit = 4128, kDeviceFrame = kDeviceSplit + kMaxSplits, kDeviceWindow = kDeviceFrame + kMaxSplits; // 最後 12 格：z-devd 的窗口
// 驅動的 DMA 記憶體：第 n 支要用 DMA 的服務。[0] 中斷、[1] Untyped、[2…] 頁框。不屬於服務：裝置沒停好以前不能收回
constexpr uint32_t kDma = 5504, kMaxDma = 5, kDmaPages = 256, kDmaEach = 2 + kDmaPages;
constexpr uint32_t kServe = kDma + kMaxDma * kDmaEach;             // 每支服務別人叫它的端點
constexpr uint32_t kCallPage = kServe + kMaxServices, kMaxCallPairs = 16; // 每一對的窗口：前一半的格子是提供的人用的，後一半是叫的人的複本
static_assert(kDeviceWindow + svc::kBigWindows + svc::kSmallWindows + 1 <= kDma && kCallPage + kMaxCallPairs * svc::kCallPages * 2 <= 8192);
// 跟服務數量有關的，每一段接著上一段。都不屬於服務自己：它死了還在
constexpr uint32_t kReply = 8192;                               // 停在停點的服務，它的回覆先存著
constexpr uint32_t kOutside = kReply + kMaxServices;            // 每支服務 4 頁：狀態、除錯、進、出
constexpr uint32_t kFlight = kOutside + 4 * kMaxServices;       // 每支服務 svc::kFlightPages 頁：飛行紀錄
constexpr uint32_t kChannel = kFlight + svc::kFlightPages * kMaxServices, kMaxChannels = 128; // 服務之間的事件通道，一對一個方向一頁
constexpr uint32_t kDebugCopy = kChannel + kMaxChannels, kDebugCopies = (2 + svc::kFlightPages) * kMaxServices + 96; // 只給 z-debugd 的對映
constexpr uint32_t kScreenCopy = kDebugCopy + kDebugCopies, kScreenCopies = 160; // 只給 z-gfx 的對映
constexpr uint32_t kLive = kScreenCopy + kScreenCopies, kLiveEach = 1 + svc::kStagePages; // 除錯工具換上的狀態圖，每支服務一份：一塊 Untyped、切成連續的頁
constexpr uint32_t kStage = kLive + kMaxServices * kLiveEach;   // z-debugd 交圖過來的地方
constexpr uint32_t kManage = kStage + svc::kStagePages;         // 每支 <manage> 的服務一頁（svc::Manage）
constexpr uint32_t kTerm = kManage + kMaxServices;              // 每支有終端機的服務一頁（svc::Term）
constexpr uint32_t kTablePage = kTerm + kMaxServices, kTablePages = 2;       // 服務表
constexpr uint32_t kScenePage = kTablePage + kTablePages, kScenePages = svc::kScenePages; // 現場頁：重啟以前寫，AI 三支看
constexpr uint32_t kWherePages = kScenePage + kScenePages, kWhereCount = 16; // 每支服務的頁框各對映在哪裡
constexpr uint32_t kImageTable = kWherePages + kWhereCount;       // 服務換版的紀錄（update.cpp）
constexpr uint32_t kImage = kImageTable + 1, kImages = 8, kImageBits = 19, kImagePages = 1u << (kImageBits - 12); // 換上去的原檔：一塊 512 KB，切成連續的頁
constexpr uint32_t kLinksPage = kImage + kImages * (1 + kImagePages); // 誰和誰有往來（links.cpp）
constexpr uint32_t kAddedPage = kLinksPage + 1;                   // 執行中加入的服務（add.cpp）
constexpr uint32_t kEditCopy = kAddedPage + 1;                    // 改正在跑的服務的某一頁時，暫時的複本
constexpr uint32_t kPicture = kEditCopy + 1, kPicturePages = 16;  // 圖形頁（chart.cpp）
constexpr uint32_t kInitStatusPage = kPicture + kPicturePages, kInitStatusPages = 2; // 自己的圖在哪個 state（svc::InitStatus）
constexpr uint32_t kStatesCopy = kInitStatusPage + kInitStatusPages, kStatesCopies = 160; // 只給 z-chart 的對映
constexpr uint32_t kMessages = kStatesCopy + kStatesCopies, kMessagesPages = 32; // 每支服務會送的 event（messages.cpp，只有開發版）
constexpr uint32_t kSharedEnd = kMessages + kMessagesPages;
constexpr uint32_t kServiceSlots = 12288, kSlotsPer = 256;      // 每支服務自己的，到 28672
static_assert(kSharedEnd <= kServiceSlots && kServiceSlots + kMaxServices * kSlotsPer <= abi::kSlotImage);
constexpr uint32_t kSlotsPerInstance = 4096;
constexpr uint32_t instance_slots(int me) { return abi::kSlotImage + uint32_t(me) * kSlotsPerInstance; } // 第 0 隻的位置是核心定的

// 每支服務的 256 格
constexpr uint32_t kUt = 0, kThread = 1, kSpace = 2, kCNode = 3, kOutsideCopy = 4, kLibCopy = 8, kChartCopy = 16, kPeerCopy = 24, kFlightCopy = 40, kFaultEp = 44, kServiceNote = 45, kSceneCopy = 46, kManageCopy = kSceneCopy + svc::kScenePages, kTermCopy = kManageCopy + 1, kOwn = 60; // kTermCopy：每個往來對象一格
constexpr uint32_t kRegionCopy = 232;     // 驅動：裝置的暫存器（最後 24 格）。<need pane> 的不是驅動，用同一段
static_assert(kTermCopy + svc::kMaxPeers <= kOwn && kRegionCopy + 24 == kSlotsPer);
// kServiceNote 不是從它的記憶體切的，重啟時不換：往來對象手上叫醒它的權能才會一直有效
constexpr uint32_t base(int id) { return kServiceSlots + uint32_t(id) * kSlotsPer; }
constexpr unsigned kServiceBits = 20;     // 每支服務 1 MB
constexpr unsigned kInstanceBits = 22;

// 兩隻 z-init 自己的東西。第 0 隻第一次是核心建立的，格子照 abi.h
struct InstanceSlots { uint32_t ut, thread, space; };
constexpr InstanceSlots kInstance[2] = {{abi::kSlotOwnUntyped, abi::kSlotThread, abi::kSlotAddressSpace}, {10, 11, 12}};
constexpr uint32_t kInstanceInfo[2] = {abi::kSlotInitInfo, 13};

// ---- z-init 自己的位址空間（兩隻一樣）----
constexpr uint64_t kInfoVa = 0x100000, kStackTop = 0x40000000, kStackPages = 16;
constexpr uint64_t kTempVa = 0x20000000;       // 填內容時暫時對映
constexpr uint64_t kTableVa = 0x21000000;
constexpr uint64_t kWhereVa = 0x21100000;
constexpr uint64_t kOutsideVa = 0x22000000;    // + 服務編號 × 0x10000
constexpr uint64_t kFilesVa = 0x24000000;
constexpr uint64_t kFbVa = 0x28000000;
constexpr uint64_t kKlogCtlVa = 0x2A000000;    // 核心日誌環的第一頁
constexpr uint64_t kStageVa = 0x2A200000;
constexpr uint64_t kBoardVa = 0x2A100000;
constexpr uint64_t kPaneVa = 0x2A108000;
constexpr uint64_t kSceneVa = 0x2A110000;
constexpr uint64_t kMessagesVa = 0x2A180000;   // + 服務編號 × svc::kMessagesRoom
constexpr uint64_t kKlogTextVa = 0x2A010000;   // 核心日誌環的內容
constexpr uint64_t kDevicesVa = 0x2A380000; // 裝置表那 11 頁
constexpr uint64_t kImageTableVa = 0x2A3F0000, kImageVa = 0x2B000000; // 換上去的原檔（update.cpp）
constexpr uint64_t kLinksVa = 0x2A3F1000, kAddedVa = 0x2A3F2000, kPictureVa = 0x2A3F3000, kInitStatusVa = 0x2A3F4000;
constexpr uint64_t kStepVa = 0x2AA00000;       // 照 Step 做事時，裝置暫存器暫時對映在這裡（小的）；大的在後面 2 MB
constexpr uint64_t kManageVa = 0x2A300000;     // + 服務編號 × 0x1000
constexpr uint64_t kFlightVa = 0x2A400000;     // 要看哪支服務的飛行紀錄才對映

// 訊號
constexpr uint64_t kSigTick = 1, kSigConsole = 2;
constexpr uint32_t sig_service(int id) { return 1u << (8 + id % 24); } // badge 只有 32 位元：幾支共用一個，醒來時那幾支都看一次
// 端點的 badge
constexpr uint32_t kBadgeService = 0x40000000, kBadgePeer = 0x20000000;
constexpr uint32_t badge_of(int id, uint32_t gen) { return kBadgeService | (gen & 0xFFFF) << 8 | uint32_t(id); }

// ---- 全域 ----
extern const InitInfo* g_info;
extern int g_me;                  // 我是第幾隻
extern const char* g_why;         // 最近一次失敗的原因

// ---- 日誌：序列埠＋看板最下面 ----
void say(const char* s);
void say_dec(uint64_t v);
void say_hex(uint64_t v);
struct Line {                     // 一行一次印完
    char b[200];
    size_t n = 0;
    Line& s(const char* t) { while (t && *t && n < sizeof b - 2) b[n++] = *t++; return *this; }
    Line& d(uint64_t v);
    Line& h(uint64_t v);
    Line& pad(size_t col) { while (n < col && n < sizeof b - 2) b[n++] = ' '; return *this; } // 對齊欄位
    void end() { b[n++] = '\n'; b[n] = 0; say(b); }
};
void check(const char* name, bool good);
int failures();
inline bool eq(const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }
uint64_t ms();                    // 一毫秒是幾個時鐘

// ---- space.cpp ----
struct Space {                    // 在哪個位址空間建東西、記憶體從哪裡切、格子用到哪裡
    uint32_t space, ut, next, end;
    uint32_t* where = nullptr; // 記下每一格的頁框對映在哪裡（虛擬頁 + 1）：除錯時要從位址找回頁框
    uint32_t base = 0;         // where[0] 是哪一格
};
bool space_init();                // 對映自己要用的：暫存頁、共用的直譯器、服務表、開機檔、每支服務的外面 4 頁
extern Space g_own;
bool make(const Space& s, Type t, unsigned bits, uint32_t slot);
bool map(Space& s, uint32_t frame, uint64_t va, uint8_t rights, uint64_t kind = 0);
bool map_copy(Space& s, uint32_t slot, uint32_t frame, uint64_t va, uint8_t rights, uint64_t kind = 0); // 先抄一份權能到 slot（0 = 下一格）
bool new_page(Space& s, uint64_t va, uint8_t rights, const uint8_t* data, size_t n, size_t at = 0, uint32_t slot = 0);
struct Elf { const uint8_t* p; uint64_t size; };
bool load_elf(Space& s, Elf e, uint64_t* entry, uint64_t lo, uint64_t hi, unsigned max_pages);
const void* elf_section(Elf e, const char* name, uint64_t* size); // 找不到 = nullptr
const char* missing_state(Elf e, const scxml::Chart* chart); // 這支程式要的、圖上卻沒有的 state；nullptr = 都有
bool main_chart(Elf e, uint64_t* at, uint64_t* size); // 內建狀態圖的原文在檔案裡的哪裡
const FileInfo* find_file(const char* name, const char* name2 = "", const char* ext = "");
const uint8_t* file_data(const FileInfo* f);
bool lib_create();                // 第一次：把直譯器抄進大家共用的頁框
bool map_lib(Space& s, uint32_t first_slot);

// ---- table.cpp ----
struct Service {                  // services.xml 的一筆
    char name[32];
    uint8_t priority;
    bool on_invoke;
    uint64_t may_invoke;          // 可以叫起哪些（位元 = 第幾支）
    uint64_t may_send;            // 可以直接送事件給哪些
    uint64_t may_call;            // 可以對哪些做 Call
    char device[20];              // <need device="virtio:2">；空的 = 不是驅動
    uint16_t dma;                 // 要幾頁 DMA 記憶體
    int8_t dma_index;             // 第幾支要 DMA 的（kDma）；-1 = 不要
    uint64_t after;               // 這些跑起來以後才啟動
    uint16_t need;                 // kNeed…
    uint8_t user;                 // <manage user=…>：替誰下命令（User）；0 = 不能用管理端點
    int8_t terminal;              // <send … as="terminal">：誰接它的終端機；-1 = 它不是終端機
    const FileInfo *elf, *statemap, *chart;
};
constexpr uint16_t kNeedConsole = 1, kNeedTrace = 2, kNeedKlog = 4, kNeedDebug = 8, kNeedScreen = 16, kNeedScene = 32, kNeedDevices = 64, kNeedPane = 128, kNeedPs2 = 256, kNeedStates = 512, kNeedDebugd = kNeedConsole | kNeedTrace | kNeedKlog | kNeedDebug;
enum User : uint8_t { kNobody, kAdmin, kGuest }; // P15 起由 z-userd 決定有誰；現在固定兩個
extern Service g_services[kMaxServices];
extern int g_count;
void read_services();
struct Grants { uint64_t send, call, invoke; }; // 哪些現有的服務可以找新的這支（位元 = 第幾支）
int free_service();
bool read_added(const char* text, size_t len, int id, uint32_t taken, Grants& g, const char** why);
void service_grant(int id, const Grants& g);
void service_withdraw(int id);

// ---- links.cpp ----
bool links_map();
bool link_service(int id);        // 替它和每一支有往來的配好位置，需要的物件準備好
void unlink_service(int id);
uint64_t neighbors(int id);       // 和它有往來的
int peer_at(int id, uint32_t k);  // 第 k 個往來對象；-1 = 空的
int callee_at(int id, uint32_t k);
int client_at(int id, uint32_t k);
int peer_slot(int id, int other); // 對方是我的第幾個；-1 = 沒有往來
int callee_slot(int id, int other);
int client_slot(int id, int other);
int channel(int from, int to);    // 第幾條通道；-1 = 沒有
bool ensure(uint32_t from, Type t, unsigned bits, uint32_t slot, uint32_t n); // 那幾格還是空的才切
uint32_t objects_made();          // ensure 切過幾個（測試用）
extern bool g_have_told;          // 接手的那隻不用再抱怨一次 services.xml

enum class State : uint8_t { Off, Starting, Running, Held, Quarantined, Abandoned, Refused };
enum class Phase : uint8_t { None, Start, Stop };
struct Entry {                    // 只放編號和計數，不放指標
    uint32_t magic;
    State state;
    Phase phase;                  // 不是 None：做到一半
    uint8_t tries;                // 這件事做了幾次還沒做完。**動手之前**就先寫
    uint8_t faults;               // 這 30 秒內
    uint32_t generation, restarts;
    uint64_t window;              // 從什麼時候開始算 30 秒
    uint8_t owner, handle;        // 被誰叫起來的：編號 + 1；它那邊的 invoke 編號
    uint8_t _pad[2];
    uint32_t check;
};
// 要做一陣子的命令（manage.cpp）。記在這裡，換人接手也查得到、接得下去
enum class JobStep : uint8_t { Empty, Noted, Acting, Done, Failed };
struct Job {
    uint32_t id;                  // 一直往上加；0 = 沒用過
    JobStep step;
    uint8_t user, op, target, tries, why; // why：Failed 的原因
    uint8_t _pad[2];
    uint32_t generation;          // 動手的時候那支服務是第幾代
    uint64_t since;               // 什麼時候開始動手
};
constexpr uint32_t kJobs = 8;
enum class FixStep : uint32_t { None, Switching, Trying, Undoing };
struct Table {
    volatile uint64_t beat[2];    // 心跳
    volatile uint32_t takeovers;  // 接手過幾次
    volatile uint32_t phase;      // 開機做到哪裡（accept.cpp；接手的人才知道要不要接著做）
    volatile uint32_t passed, failed; // 檢查的編號接著算
    volatile uint32_t rebuilt;    // 備的死過幾次
    volatile uint64_t reboot_at;  // 收日誌的開機：什麼時候重開機。0 = 沒有這回事
    volatile uint32_t live[kMaxServices]; // 除錯工具換上的狀態圖有多大；0 = 沒有
    volatile uint64_t builtin;    // 這些服務（位元 = 編號）不用開機檔換過的圖，改用內建的（fix.cpp）
    volatile uint64_t tried;      // 這些試過內建的圖，還是會當掉：不再試
    volatile uint32_t fix_step, fix_target; // z-fix 做到哪一步（FixStep）、哪一支。先記再動手
    volatile uint32_t fix_generation; // 那支服務第幾代是用內建的圖啟動的
    volatile uint32_t screen;     // 畫面借給了第幾代的 z-gfx；0 = z-init 自己畫（screen.cpp）
    volatile uint32_t next_job;
    volatile uint32_t last_crash; // 最近當掉的是哪一支（編號 + 1）；0 = 沒有
    Job job[kJobs];
    char where[2][64];            // 兩隻各自在哪個 state
    // ---- 只給測試用 ----
    volatile uint32_t poison;     // 啟動這支（編號 + 1）就害死主 z-init
    volatile uint32_t unbuildable; // 這支（編號 + 1）一直啟動失敗
    volatile uint32_t inject;     // 備的要對主的做什麼（accept.cpp）
    volatile uint32_t fix_poison; // z-fix 記下這一步就害死主 z-init
    volatile uint32_t fix_ms;     // 試用多久，毫秒；0 = 30 秒（z-fix、z-add）
    volatile uint32_t add_poison; // z-add 記下這一步就害死主 z-init
    volatile uint32_t storm_left, seed, quarantined, expect, mark, peer_was;
    Entry e[kMaxServices];
};
static_assert(sizeof(Table) <= kTablePages * kPage);
Table& table();
inline uint64_t bit(int id) { return 1ull << id; }
void seal(Entry& e);
bool sound(const Entry& e);
void begin(int id, Phase p);
void finish(int id, State s);
void table_reset();

// ---- services.cpp ----
svc::Status& status_of(int id);
svc::Debug& debug_of(int id);
svc::EventRing& to_service(int id);   // 和 z-init 之間的兩條通道
svc::EventRing& from_service(int id);
void copy_status(int id, char (&state)[64], char (&event)[48]); // 對方可能正在寫壞它
bool send_event(int id, const char* ev, const svc::Body& body = {});
template <class M> requires requires { M::kName; } bool send_event(int id, const M& m) { return send_event(id, M::kName, svc::pack(m)); }
int find_service(const char* name); // -1 = 沒有
struct LastFault {
    int id;
    uint64_t kind, access, addr, pc;
    char where[80], state[64], event[48];
    bool stop, channel, lost, stuck, kept; // 停點、中斷點、單步（不是當掉）；事件通道寫壞了；故障的訊息跟著前一隻 z-init 不見了；沒有在動；回覆先存著，還能繼續
};
extern LastFault g_last;
void report_fault(int id);
void write_scene(int id);         // g_last 記到現場頁
inline svc::Scene& scene() { return *reinterpret_cast<svc::Scene*>(kSceneVa); }
bool has_chart(int id);           // 有換過的圖可以用：除錯工具換上的，或開機檔的
bool reload_chart(int id, const char* text, uint32_t size, uint64_t* phys); // 換狀態圖，重啟它。讀不懂、少了程式要的 state 就不換
bool service_build(int id, bool* refused); // 失敗：原因在 g_why；*refused = 這個檔不能用，再試也一樣
void service_teardown(int id);
void publish(int id);             // 告訴往來對象它現在在不在。沒變就什麼都不做
extern uint32_t g_broken;         // 有幾次服務回報通道被寫壞
void service_pump(int id);        // 處理它送來的事件、請求
void tell_owner(int owner, svc::RingOp op, int handle);
bool service_wake(int id);        // 停著給人看的，從現在的 PC 繼續
bool tell_debugd(int id, const char* ev, const svc::Body& body); // service.*。false = 它不在，或說的就是它自己
void services_init();             // 端點、訊號、每支服務的記憶體。只做一次
bool service_objects(int id);     // 它的記憶體、共用頁、訊號。已經有的就用原來的
bool service_mine(int id);        // 對映進我自己的位址空間。兩隻 z-init 各做一次
bool built(int id);               // 有這支的執行緒（在跑、停著、剛啟動）
bool attach(int id, int other);   // other 剛加入：正在跑的 id 拿到和它往來要用的
void let_go(int id, int other);   // other 要移除：請 id 不要再碰和它共用的頁
void nudge(int id);               // 叫醒它，讓它的主迴圈再跑一圈
void detach(int id, int other);   // 真的收回
void debug_show(int id);          // z-debugd 看得到新加入的這支
void service_forget(int id);      // 移除以後：和沒用過一樣
uint32_t biggest_ram();           // 最大的一塊 RAM 在哪一格：大塊的東西都從這裡切
void console_init();
void take_console();              // 接手以後
int find_need(uint16_t need);       // 清單上拿這樣東西的服務，不管有沒有在跑；-1 = 沒有
int service_needing(uint16_t need); // 拿到這樣東西、而且在跑的服務；-1 = 沒有
int console_owner();              // 序列埠交給了哪支服務；-1 = 在自己手上
inline abi::KlogCtl& klog() { return *reinterpret_cast<abi::KlogCtl*>(kKlogCtlVa); }
inline abi::HostMail& host_mail() { return *reinterpret_cast<abi::HostMail*>(kKlogCtlVa + abi::HostMail::kOffset); }

// ---- service.cpp：class service，每支服務一份 z-service.scxml ----
bool life_init(bool allow_external);
bool life_open(int id);           // 這一格的 z-service 圖：還沒有就準備好，還沒開始跑
bool life_empty(int id);          // 空位的圖重新開始，停在 off
void life_services();             // primary.services：還沒跑的跑起來、重建被隔離的
void life_event(int id, const char* ev);
bool life_in(int id, const char* state);
const char* life_state(int id);
void life_start(int id, int owner, int handle); // <invoke>
void life_stop(int id, bool finished);          // finished：它自己走到 <final>
void life_refuse(int id);         // 介面版本不合
void life_tick();
void life_command(int id, const char* ev); // z-debugd 送來的
void life_stalled(int id);        // 還在跑，但沒在做事：重啟它，要算次數
void life_debugd_gone(int dbg);   // z-debugd 不在了：停著等它的都重啟
void restart(int id);             // 使用者要的重啟：次數歸零
void check_table();               // 接手：核對服務表，可疑的先隔離
bool has_states(const scxml::Chart* c, const char* const* want, const char** why);
void step();                      // 等一件事、處理一件事
void set_tick(uint64_t period_us);
void heartbeat();
template <class F> bool until(F&& done, uint64_t limit_ms) { // 一邊照常監督，一邊等
    for (uint64_t t0 = now(); !done(); step()) if (now() - t0 > limit_ms * ms()) return false;
    return true;
}
extern bool g_quiet;              // 驗收時大量重啟，不要每次都印

// ---- instance.cpp ----
bool build_peer();                // 建立另一隻（備），等它開始跳動
void teardown_peer();
void check_peer();                // 備的還在不在；不在就送事件給角色的圖

// ---- init.cpp：class init，角色 z-init.scxml ----
bool role_init(bool first);       // first：開機的第一隻，可以用開機檔換過的圖
const zt::ChartText& builtin_chart(const char* name);
void role(const char* ev);
bool role_in(const char* state);
struct Where { const char *name, *state; };
Where show_where(const char* name, const char* state); // 正在替哪支服務做什麼。寫在共享頁：我死了，備的才說得出死在哪裡。回傳原來的
extern "C" [[noreturn]] void zi_spin(uint64_t); // 測試「卡住」用

// ---- board.cpp ----
// devices.cpp：裝置
bool devices_map();               // 裝置表的頁，兩隻共用
struct DeviceFrame { uint32_t slot; unsigned bits; uint64_t base; };
bool device_frame(uint64_t phys, unsigned bits, DeviceFrame& out); // 蓋住 phys 的那一格；早就切成比較大的，就給大的
bool devices_give(int id, Space& sp); // <need devices>：z-devd 要的
void devices_take_back(int id);
void on_device(int id, const Msg& m);
uint32_t device_count();
const svc::Device& device_at(uint32_t i);
bool devices_finished();          // 找完一輪了
uint32_t device_rounds();
// 驅動：替它找裝置、停裝置（§8.5）
bool drivers_init();              // DMA 記憶體，只切一次
bool ps2_give(int id);            // <need ps2>
bool driver_give(int id, Space& sp);
bool driver_memory(int id);       // 執行中加入的驅動：準備好 DMA 記憶體
bool driver_free(int id);         // 移除：裝置還給大家。false = 停不下來，那塊記憶體以後都不用
bool driver_take_back(int id);    // 停下裝置再收回。false = 停不下來：那塊 DMA 記憶體不能動，這支不能再啟動
int device_owner(uint32_t i);     // 第幾個裝置給了誰；-1 = 沒有
// calls.cpp：<call>
int call_pair(int from, int to);  // 第幾對；-1 = 沒有（links.cpp）
bool calls_ready(int from, int to);
bool give_client(int id, uint32_t k, Space& sp, svc::Boot& boot);
bool give_callee(int id, uint32_t k, Space& sp, svc::Boot& boot);
void take_client(int id, uint32_t k);
void take_callee(int id, uint32_t k);
bool calls_give(int id, Space& sp, svc::Boot& boot);
void calls_take_back(int id);
uint64_t callers_of(int id);
void calls_gone(int id);          // 它不會再回來了：等著它的都放開
bool device_steps(const svc::Step* s, uint32_t n, const char** why); // 照著做；false = 100 ms 內沒停好
bool board_map();                 // 文字頁。之後 say 的字才會留在看板上
bool board_open();               // 有畫面可以用嗎（沒有，或核心在用畫面收日誌 = false）
void board_pen(bool mine);        // true：從現在起自己畫，先整個重畫；false：停筆，只寫文字頁
bool board_drawing();
uint32_t board_changes();         // 文字頁變到第幾次了
void board_draw();
bool board_give(int id, Space& sp); // <need screen>：畫面、文字頁、states.tbl；<need pane>：下半的文字頁
void board_log(const char* s);

// ---- screen.cpp：class screen，畫面現在歸誰 z-screen.scxml ----
bool screen_init();
void screen_start();              // 變成主的以後
bool screen_in(const char* state);
void screen_event(const char* ev);
void screen_tick(uint32_t changes); // 每 100 ms：文字頁變到第幾次了

// ---- fix.cpp：class fix，AI 的修正提案 z-fix.scxml ----
bool fix_init();
void fix_start();                 // 服務都認回來以後；已經在跑就不做事
bool fix_in(const char* state);
void fix_propose(int from, int id);
void fix_fault(int id);           // 這支服務當掉了
void fix_tick();
// update.cpp：服務換版（§4.4）。字串都是給使用者看的；nullptr = 沒問題
bool update_init();
void update_start();
void update_fault(int id);
void update_tick();
bool update_in(const char* state);
bool update_failed();             // 上一次換版退回來了
bool update_ready(int id);        // 新版跑起來了，試用中
int update_target();
bool images_map();
void images_apply();              // 接手以後：照紀錄換回各支服務現在用的原檔
const uint8_t* image_data(const FileInfo* f);
const char* stage(char what, uint32_t at, const volatile char* from, uint32_t size);
const char* staged_problem(int id);
uint64_t staged_code();
void staged_agree();               // 記下給使用者看的是哪一份（SHA-256）
bool staged_agreed();              // 現在收著的就是那一份
const Sha256& staged_sha();
bool staged_manifest(const char** text, uint64_t* size); // 新服務帶的那一筆 <service>
const char* staged_name();
uint64_t staged_size();
const char* staged_unfit();       // 檔案本身有沒有問題，不管是哪一支
bool image_take(int id);          // 收好的檔案給這支新的服務用
void image_free(int id);
bool image_layout(uint32_t k, uint32_t& frame); // 第 k 塊原檔有沒有 .layout；frame = 第一頁
bool image_same(const FileInfo* f); // 還是當初那一份（SHA-256）
const char* zh(const char* why);  // 給使用者看的原因
bool staged_chart(int id);
const char* version_of(int id, bool staged);
bool update_begin(int id);
bool rollback_possible(int id);
bool rollback_begin(int id);
void service_boot_files(int id);  // 用開機檔的那一份（table.cpp）
bool check_elf(Elf e, unsigned max_pages); // 只檢查，不載入

// ---- add.cpp：class add，執行中加入、移除服務 z-add.scxml（§4.5）----
bool added_map();
void added_sync(bool primary);    // 照共用的紀錄補上、拿掉。備的每次醒來都做，接手時才沒有新的事要做
bool add_init();
void add_start();
void add_fault(int id);
void add_tick();
bool add_in(const char* state);
bool add_begin();                 // 檔案收好、使用者同意了
bool remove_begin(int id);
bool is_added(int id);
int add_target();                 // 正在處理（或剛處理完）的是哪一支
const char* add_name();           // 它的名稱：移除以後也還說得出來
bool add_failed();                // 上一次加入，結果又移除了
bool add_ready();                 // 跑起來了，試用中（或已經留下）
const char* add_problem(Service& s, Grants& g); // 檢查收好的檔案；nullptr = 可以加

// ---- chart.cpp：在螢幕上看流程圖（z-chart）要準備的 ----
bool picture_map();
bool states_give(int id, Space& sp); // <need states>
void states_take_back(int id);
void layouts_changed();
void own_chart(const scxml::Chart* c, const char* text, size_t size); // 我自己的圖，載入時登記
void life_chart(const char* text, size_t size); // 每支服務那一份 z-service 用的
void chart_tick();                // 每 100 ms：寫自己的狀態頁
uint64_t chart_number(int id);    // 回給 z-shell 的（ManageOp::Chart）；id = kMaxServices 是 z-init
int chart_next(int from, int by);

// ---- messages.cpp：每支服務自己會送的 event 長什麼樣子，只給人看（開發版才有）----
#ifndef ZETON_RELEASE
bool messages_map();
const char* messages_unfit(Elf e);
void messages_publish(int id);
void messages_forget(int id);
#else
inline bool messages_map() { return true; }
inline const char* messages_unfit(Elf) { return nullptr; }
inline void messages_publish(int) {}
inline void messages_forget(int) {}
#endif
const svc::MessageDef* message_of(uint32_t from, const char* event); // from：誰送的（服務編號），0 = 不知道；沒有 = nullptr

// ---- manage.cpp ----
void on_manage(int id, const Msg& m); // <manage> 的服務送來的 Call
void manage_tick();               // 做記下來的工作
bool note_restart(int id);        // 測試：記一個重啟的工作，還沒做
bool jobs_active();
void kill_service(int id);        // 讓它跳到空指標：走正常的故障流程
uint32_t service_pages(int id);   // 用了幾頁

void self_test();
void accept();                    // 主的第一次啟動、和接手之後都會呼叫；看 Table::phase 決定做什麼
bool standby_hook();              // 備的每次醒來：測試時對主的動手。true = 動了手，等著接手就好

} // namespace zeton::zi
