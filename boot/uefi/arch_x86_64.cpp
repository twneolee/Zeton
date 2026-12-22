// Zeton UEFI Loader — x86_64 交接
// UEFI 已經是 64 位元長模式、identity map；kernel 連結在實體位址，直接以 SysV ABI 呼叫：rdi = BootInfo*
#include "loader.h"

extern "C" [[noreturn]] void zeton_loader_handoff(uint64_t entry, zeton::BootInfo* bi, const loader::Range*, uint32_t) {
    asm volatile("cli");
    typedef __attribute__((sysv_abi, noreturn)) void (*KernelEntry)(zeton::BootInfo*);
    reinterpret_cast<KernelEntry>(entry)(bi);
}

static inline uint64_t rdtsc() {
    uint32_t lo, hi;
    asm volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi));
    return uint64_t(hi) << 32 | lo;
}
static inline void cpuid(uint32_t leaf, uint32_t& a, uint32_t& b, uint32_t& c) {
    uint32_t d;
    a = leaf;
    c = 0;
    asm volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
}

extern "C" uint64_t zeton_loader_clock_hz(EFI_BOOT_SERVICES* bs) {
    uint32_t max, a, b, c;
    cpuid(0, max, b, c);
    if (max >= 0x15) {
        cpuid(0x15, a, b, c); // TSC = 晶振 c × b / a；c 是 0 代表晶振頻率沒寫，用量的
        if (a && b && c) return uint64_t(c) * b / a;
    }
    uint64_t t = rdtsc();
    bs->Stall(20000);
    return (rdtsc() - t) * 50;
}
