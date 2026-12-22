// Zeton UEFI Loader — x86_64 交接
// UEFI 已經是 64 位元長模式、identity map；kernel 連結在實體位址，直接以 SysV ABI 呼叫：rdi = BootInfo*
#include "loader.h"

extern "C" [[noreturn]] void zeton_loader_handoff(uint64_t entry, zeton::BootInfo* bi, const loader::Range*, uint32_t) {
    asm volatile("cli");
    typedef __attribute__((sysv_abi, noreturn)) void (*KernelEntry)(zeton::BootInfo*);
    reinterpret_cast<KernelEntry>(entry)(bi);
}
