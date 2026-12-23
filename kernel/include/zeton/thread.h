// Zeton — 執行緒與排程（設計 §9）
//
// 核心是事件式的：從使用者空間進來，暫存器放在例外堆疊上（arch::Context），處理完直接回去。
// 只有要換執行緒時才把它搬進舊的 TCB、把新的搬出來，所以不換人的系統呼叫不用多抄一次。
// ★ 目前執行緒的 ctx 是舊的；要看它的暫存器得看堆疊上那份。
//
// 64 級優先權，數字大的先跑；同級輪流，一次 10 ms。0 級只有 kmod（核心裡跑 SCXML 模組的那條）。
// 沒有固定的 tick：同級還有別人在等時才設鬧鐘。
#pragma once
#include <zeton/arch.h>
#include <zeton/cap.h>
#include <zeton/trap.h>

namespace zeton {

using abi::ThreadState;

struct Thread {                 // 1 KB
    uint8_t type, version;      // 物件開頭都有（設計 §3.1）
    ThreadState state;
    uint8_t prio;
    uint32_t id;                // 日誌用
    Thread *next, *prev;        // 就緒佇列
    uint64_t fault_pc, fault_addr, fault_code;
    cap::CapSlot cspace, vspace, fault_ep; // 真的權能：在衍生串列上，撤銷得到
    arch::Context ctx;
};
static_assert(sizeof(Thread) <= 1024);

struct Queue { Thread *head, *tail; };

namespace sched {

void init();                    // 把目前正在跑的當成 kmod
bool is_kmod(const Thread* t);
Thread* current();
// 每次要離開核心時呼叫：需要換人就把 c 換成下一條的暫存器
void leave(arch::Context& c);
void on_timer();
void yield();
void kick();                    // kmod 用：剛讓執行緒就緒，盡快發生一次中斷來換人
void set_alarm(uint64_t deadline); // kmod 睡覺前用

} // namespace sched

namespace thread {
void created(cap::CapSlot* s);
void destroyed(Thread* t);
void ready(Thread* t);          // 放進就緒佇列
void stop(Thread* t, ThreadState why);
void fault(Thread* t, arch::Context& c, const FaultInfo& f); // 使用者程式出錯

cap::Status configure(Thread* t, cap::CapSlot* cnode, cap::CapSlot* as, cap::CapSlot* ep);
cap::Status set_regs(Thread* t, uint64_t pc, uint64_t sp, uint64_t arg);
cap::Status resume(Thread* t);
} // namespace thread

// 系統呼叫（core/syscall.cpp）
void syscall(arch::Context& c);

namespace init {
// 載入 init.elf、建立它的權能並讓它就緒。失敗回傳原因；*missing = 根本沒有 init.elf
const char* start(const BootInfo& bi, bool* missing);
} // namespace init

} // namespace zeton
