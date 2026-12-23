// Zeton — 同步 IPC（設計 §8）
//
// Endpoint 是會合點：送的人和收的人碰面，核心把 tag 和 7 個字從一邊的暫存器搬到另一邊，中間不存。
// 沒人來就排隊，端點上不會同時有人在等著送、又有人在等著收。
// Call 之後，收下的人欠一個回覆：server->caller ↔ client->replier；要晚點再回，就用 SaveReply 變成一個 Reply 權能。
//
// 快速路徑（fast）只做最常見的情況，做不到就什麼都不改、交給一般路徑。兩條路的結果必須一模一樣，
// test/host/ipc_test.cpp 用同一串隨機操作對答案。
#pragma once
#include <zeton/thread.h>

namespace zeton::ipc {

struct Endpoint {               // 64 bytes
    uint8_t type, version;
    uint8_t receiving;          // 排隊的是要收的人（1）還是要送的人（0）；沒有人排隊時沒有意義
    Thread *head, *tail;
};
static_assert(sizeof(Endpoint) <= 64);

constexpr uint64_t kTagCap = 8;                       // tag 的第 3 位元：帶一個權能
constexpr uint64_t kReservedLabel = 0xFFFFFFF0;       // 這個以上的 label 只有核心能用

// 系統呼叫的入口：先試快速路徑，不行就走 trap_syscall。回傳接著要跑的那條的 Context
arch::Context* enter(arch::Context& c);
cap::Status slow(Thread* self, abi::Op op, uint32_t cap_index); // 狀態由呼叫者寫進 D；Status::Again 以外都算做完

void created(cap::CapSlot* s);
void destroyed(Endpoint* ep);                         // 排隊的人都拿到 Aborted
void reply_gone(const cap::CapSlot& c);               // Reply 權能沒了：等回覆的人拿到 Aborted
void reply_moved(cap::CapSlot* s);
void cancel(Thread* t);                               // t 不等了（Suspend、銷毀）：離開佇列、和回覆的人斷開
void drop_caller(Thread* t);                          // t 不會回覆了：它的呼叫者拿到 Aborted

} // namespace zeton::ipc
