// Zeton — 架構抽象層（每個平台在 kernel/arch/<arch>/ 實作）
#pragma once
#include <stdint.h>
#include <zeton/boot_info.h>

namespace zeton::arch {

// 照 BootInfo.platform 開主控台；nullptr（BootInfo 不能用）時用各架構的慣例位址，至少印得出錯誤
void early_console_init(const PlatformInfo* p);
void early_console_putc(char c);
void early_console_remap(void* regs);   // 換到正式頁表後，UART 暫存器的新位址

void cpu_init();                        // 例外向量、保護功能（NX、WP、SMEP、SMAP…）；kmain 最先呼叫
void drop_low_mappings(uint64_t delta); // 拿掉低半部的恆等對映（正式頁表本來就沒有；ARM 的低半部是另一個暫存器）
void tlb_sync_new();                    // 新增對映後呼叫：讓 CPU 看得到新的頁表項目
[[noreturn]] void halt_forever();
void cpu_relax();

} // namespace zeton::arch

// entry.S：換核心頁表。delta = 執行位址 − 實體位址
extern "C" void zeton_arch_switch_root(uint64_t root_pa, uint64_t delta);

// 各架構的例外入口呼叫：印出原因、位址、在哪個 state，然後停住
namespace zeton {
enum class Fault : uint8_t { Read, Write, Exec, Illegal, Other };
[[noreturn]] void fatal_trap(Fault kind, const char* name, uint64_t code, uint64_t pc, uint64_t addr);
}
