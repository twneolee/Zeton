// Zeton — 例外與中斷（設計 §6）
//
// 各架構的入口（entry.S）把暫存器存成 arch::Context，再呼叫 trap_fault／trap_irq。
// 核心裡只有 kmod（kmain 的主迴圈和它執行的 SCXML 動作）會被中斷；處理例外、中斷的程式全程關中斷，
// 而且用自己的堆疊，所以核心堆疊爆掉時也能處理。
#pragma once
#include <stdint.h>
#include <zeton/arch.h>

namespace zeton {

enum class Fault : uint8_t { Read, Write, Exec, Illegal, Other, Break, Arith, Fpu };

struct FaultInfo {
    Fault kind;
    bool fatal;        // 機器層級的錯（NMI、#DF、SError…）：不管在哪裡發生都停機
    const char* name;  // 架構自己的名稱
    uint64_t code;     // 錯誤碼／ESR／scause
    uint64_t addr;     // 存取位址；沒有就是 0
};

constexpr uint32_t kTimerIrq = 0xFFFFFFFF;

// ---- 各架構呼叫（關著中斷）----
void trap_fault(arch::Context& c, const FaultInfo& f); // 回來 = 照 c 繼續執行
void trap_irq(uint32_t irq);                           // 可以連續呼叫好幾次；之後要呼叫 sched::leave
arch::Context* trap_syscall(arch::Context& c);

namespace trap {

void init(const PlatformInfo& p);   // 記下主控台的中斷號
// 執行模組的動作。故障時印出位置、丟掉這次動作並回傳 false（kernel 自己的動作不走這裡：故障就停機）
bool run_guarded(const char* module, const char* state, void (*fn)());

// kmod 的主迴圈用：上次 clear_wake 之後有沒有中斷進來。關著中斷時看，才不會漏掉
bool wake_pending();
void clear_wake();
void console_feed(int ch);          // 主控台收到一個字（關著中斷呼叫）
int console_char();                 // 主控台收到的字；沒有是 -1

} // namespace trap
} // namespace zeton
