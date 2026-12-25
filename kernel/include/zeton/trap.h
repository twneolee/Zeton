// Zeton — 例外與中斷（設計 §6）
//
// 每次進核心走的那一趟：user → syscall／timer／irq／fault → leaving → user，畫在 kernel/trap.scxml。
// 圖是規格，不由直譯器跑（一次 IPC 整趟約 221 條指令，光走圖就要兩千多條）；class trap 的函式名稱就是 state 名稱，
// 主機端測試（kernel/test/host/ipc_test.cpp）替每次進出對答案。
//
// 各架構的入口（entry.S）把暫存器存成 arch::Context，再叫這裡的函式。IPC 從 ipc::enter 進來，快的直接換到對方。
// 核心裡只有 bdm（bdm.cpp 的主迴圈和它執行的 SCXML 動作）會被中斷；處理例外、中斷的程式全程關中斷，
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

constexpr uint32_t kStrayIrq = 0xFFFFFFFE; // 沒有對應的線

// 走了圖上的哪一條。平常什麼都不做；主機端測試定義 ZETON_CHECK_THREAD_STATE，攔下來對答案
#ifdef ZETON_CHECK_THREAD_STATE
void trap_moves(const char* event);
#define ZETON_TRAP(event) trap_moves(event)
#else
#define ZETON_TRAP(event) ((void)0)
#endif

class trap {
  public:
    // ---- 圖上的 state。各架構呼叫，關著中斷 ----
    static arch::Context* syscall(arch::Context& c);              // 快速路徑做不到的系統呼叫。回傳接著要跑的
    static void timer();                                          // 之後要呼叫 leaving
    static void irq(uint32_t n);                                  // 裝置中斷。還有別的線就再呼叫一次；全部收完呼叫 irq_done，再 leaving
    static void fault(arch::Context& c, const FaultInfo& f);      // 回來 = 照目前這條繼續執行（已經 leaving 過）；核心自己的錯不會回來
    static void leaving();                                        // 挑下一條

    // ---- 圖上的 event，動作裡看不出來的由各架構來說 ----
    static void irq_done() { ZETON_TRAP("done"); }                // 這一趟的線全部收完了
    static void spurious() { ZETON_TRAP("spurious"); }            // 進來了卻沒有事。之後要呼叫 leaving

    // ---- 工具 ----
    static void init(const PlatformInfo& p);   // 記下主控台的中斷號
    // 執行模組的動作。故障時印出位置、丟掉這次動作並回傳 false（kernel 自己的動作不走這裡：故障就停機）
    static bool run_guarded(const char* module, const char* state, void (*fn)(void*), void* self);
    // bdm 的主迴圈用：上次 clear_wake 之後有沒有中斷進來。關著中斷時看，才不會漏掉
    static bool wake_pending();
    static void clear_wake();
    static void console_feed(int ch);          // 主控台收到一個字（關著中斷呼叫）
    static int console_char();                 // 主控台收到的字；沒有是 -1

  private:
    [[noreturn]] static void panic(const arch::Context& c, const FaultInfo& f);
};
} // namespace zeton
