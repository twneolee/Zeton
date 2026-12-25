// Zeton — 執行緒與排程（設計 §9）
//
// 核心是事件式的：進核心時，entry.S 把暫存器直接存進目前執行緒 TCB 的 ctx，處理完從 g_root.current 的 ctx 還原。
// 換執行緒只要改 current，不用抄暫存器。
//
// 64 級優先權，數字大的先跑；同級輪流，一次 10 ms。0 級只有 idle（開機時跑 kernel.scxml，之後只會睡）。
// 沒有固定的 tick：同級還有別人在等時才設鬧鐘。
#pragma once
#include <zeton/arch.h>
#include <zeton/cap.h>
#include <zeton/trap.h>

namespace zeton {

using abi::ThreadState;

namespace ipc { struct Endpoint; }

// 每次改狀態都是 kernel/thread.scxml 上的一條轉移。主機端測試定義 ZETON_CHECK_THREAD_STATE，攔下每一次指定來對答案
#ifdef ZETON_CHECK_THREAD_STATE
struct Thread;
void thread_state_changes(void* cell, ThreadState from, ThreadState to);
struct ThreadStateCell {
    ThreadState v;
    operator ThreadState() const { return v; }
    ThreadState operator=(ThreadState to) { thread_state_changes(this, v, to); return v = to; }
};
#else
using ThreadStateCell = ThreadState;
#endif

struct Thread {                 // 1 KB
    uint8_t type, version;      // 物件開頭都有（設計 §3.1）
    ThreadStateCell state;
    uint8_t prio;
    uint32_t id;                // 日誌用
    Thread *next, *prev;        // 就緒佇列，或端點上的佇列
    // ---- IPC（zeton/ipc.h）----
    Thread* caller;             // 我還欠它一個回覆
    Thread* replier;            // 我在等它回覆（ReplyWait）
    cap::CapSlot* reply_cap;    // 我在等這個 Reply 權能被用掉（ReplyWait，replier 是空的）
    ipc::Endpoint* waiting_on;  // SendWait、RecvWait
    uint32_t badge;             // SendWait：送的時候用的權能的 badge
    uint32_t recv_slot;         // 收到的權能放哪一格；0 = 不收
    bool calling;               // SendWait：是 Call
    bool faulting;              // SendWait、ReplyWait：核心替它送的故障訊息，不是它自己送的。暫存器是當時的現場，不能動
    bool slow;                  // 下次 ReplyRecv 不能走快速路徑：有訊號沒收，或欠的是故障的回覆。多設沒關係，一般路徑會清掉
    bool step;                  // 下次跑只跑一條指令
    abi::FaultKind fault_kind;
    uint8_t fault_access;
    uint64_t fault_pc, fault_addr, fault_code;
    uint64_t timer_at, timer_bits; // 0 = 沒有設
    Thread *timer_next, *timer_prev;
    cap::CapSlot cspace, vspace, fault_ep, ntfn; // 真的權能：在衍生串列上，撤銷得到
    uint8_t line_len;           // DebugPutc（一行一行）：還沒印的
    char line[159];
    arch::Context ctx;
};
static_assert(sizeof(Thread) <= 1024);

struct Queue { Thread *head, *tail; };

namespace sched {

void init();                    // 把目前正在跑的當成 idle
bool is_idle(const Thread* t);
Thread* current();
// 每次要離開核心時呼叫：需要換人就換掉 g_root.current
void leave();
void handoff(Thread* from, Thread* to); // IPC 快速路徑：current 已經換成 to，時間片和鬧鐘跟著換
void on_timer();
void yield();
void kick();                    // 開機那條用：剛讓執行緒就緒，盡快發生一次中斷來換人
void set_alarm(uint64_t deadline); // 最晚這時候要有一次計時器中斷（已經設得更早就不動）

} // namespace sched

namespace thread {
void created(cap::CapSlot* s);
void destroyed(Thread* t);
void ready(Thread* t);          // 放進就緒佇列
void ready_front(Thread* t);    // 排在同級最前面
void stop(Thread* t, ThreadState why);
void fault(Thread* t, arch::Context& c, const FaultInfo& f); // 使用者程式出錯

cap::Status configure(Thread* t, cap::CapSlot* cnode, cap::CapSlot* as, cap::CapSlot* ep);
cap::Status set_regs(Thread* t, uint64_t pc, uint64_t sp, uint64_t arg);
cap::Status read_regs(Thread* t, uint64_t group, uint64_t (&v)[6]);
cap::Status write_regs(Thread* t, uint64_t group, const uint64_t (&v)[6]);
cap::Status set_step(Thread* t, bool on);
cap::Status resume(Thread* t);
cap::Status bind(Thread* t, cap::CapSlot* ntfn); // nullptr = 解除
cap::Status set_timer(Thread* t, uint64_t at, uint64_t bits);
void give_up(Thread* t);        // 故障了，沒有人救：停在 Faulted
} // namespace thread

// 系統呼叫（core/syscall.cpp）
void syscall(arch::Context& c);

namespace init {
// 載入 z-init.elf、建立它的權能並讓它就緒。失敗回傳原因；*missing = 根本沒有 z-init.elf
const char* start(const BootInfo& bi, bool* missing);
void lost(); // 兩隻 z-init 都死了：印出來，開發版停住、出貨版重開機。還在開機時什麼都不做，由 kernel.scxml 走到 degraded
} // namespace init

} // namespace zeton
