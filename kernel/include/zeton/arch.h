// Zeton — 架構抽象層（每個平台在 kernel/arch/<arch>/ 實作）
#pragma once
#include <stdint.h>
#include <zeton/boot_info.h>
#include <zeton/arch_context.h> // Context（暫存器現場）、ctx_pc、ctx_set_pc、ctx_irqs_on、ctx_unwind、
                                 // ctx_is_user、ctx_init_user、ctx_d、ctx_mr（i = 0 是 tag）

namespace zeton::arch {

// 照 BootInfo.platform 開主控台；nullptr（BootInfo 不能用）時用各架構的慣例位址，至少印得出錯誤
void early_console_init(const PlatformInfo* p);
void early_console_putc(char c);
bool early_console_direct();            // 有自己的 UART（不是沒有、也不是請韌體代印）：可以交給使用者空間
void early_console_remap(void* regs);   // 換到正式頁表後，UART 暫存器的新位址

void cpu_init();                        // 例外向量、保護功能（NX、WP、SMEP、SMAP…）；kmain 最先呼叫
void drop_low_mappings(uint64_t delta); // 拿掉低半部的恆等對映（正式頁表本來就沒有；ARM 的低半部是另一個暫存器）
void tlb_sync_new();                    // 新增對映後呼叫：讓 CPU 看得到新的頁表項目
[[noreturn]] void halt_forever();
void reboot();                          // 重開機但不斷電；沒有辦法時會回來
void cpu_relax();
void ctx_print(const Context& c);       // panic 時印暫存器
void step_mode(bool on);                 // 換到（或換掉）正在單步的執行緒時呼叫
void set_trap_frame(Context* c);        // 下次進核心把暫存器存到這裡；之後由 entry.S 在每次離開核心時更新

// ---- 主控台輸入 ----
void early_console_rx_irq();            // 收到字時發中斷
int early_console_getc();               // 沒有字回傳 -1

// ---- 中斷與時間（arch/<架構>/irq.cpp）----
// 全部的線先遮住，計時器準備好。失敗回傳原因。之後還要 irq_enable()
const char* irq_init(const PlatformInfo& p);
uint64_t irq_end();                     // GICv3：redistributor 的結尾（不含）；其他 0
const char* irq_name();                 // 中斷控制器／計時器的名稱（日誌用）
void irq_mask(uint32_t irq);
void irq_unmask(uint32_t irq);
bool msi_message(uint32_t irq, uint64_t& addr, uint32_t& data); // 這個編號可以給 MSI 用：裝置要往哪裡寫什麼。false = 不行
bool irq_usable(uint32_t irq);          // 有這條線，而且可以交給驅動（不是核心自己的計時器）
void irq_enable();
void irq_disable();
bool irq_save();                        // 關中斷，回傳原來有沒有開
inline void irq_restore(bool on) { if (on) irq_enable(); }
uint64_t now();                         // 時鐘的原始值，頻率是 PlatformInfo::clock_hz
void set_alarm(uint64_t deadline);      // 一次性；到了會呼叫 trap::timer()。可能提早一點，不會漏
// 關著中斷呼叫：睡到有中斷、處理完它、再關著中斷回來。呼叫前就在等的中斷不會漏掉
void wait_for_interrupt();

// ---- 使用者的位址空間 ----
void activate_aspace(uint64_t root_pa, uint32_t id); // root_pa = 0：只留核心
unsigned asid_bits();                   // 硬體的編號有幾個位元可用；0 = 沒有用，每次切換都清 TLB
// active：這個位址空間正在用。沒在用的，切換時本來就會清的架構不用做事
void tlb_flush_page(uint32_t id, uint64_t va, bool active);
void tlb_flush_aspace(uint32_t id, bool active);
void sync_icache(const void* p, uint64_t size); // 剛寫好的程式要執行之前
// I/O port（只有 x86_64；其他架構不會有這種權能）
uint32_t port_in(uint16_t port, unsigned width);
void port_out(uint16_t port, unsigned width, uint32_t v);

} // namespace zeton::arch

// entry.S：換核心頁表。delta = 執行位址 − 實體位址
extern "C" void zeton_arch_switch_root(uint64_t root_pa, uint64_t delta);

extern "C" void zeton_guard_fail();
