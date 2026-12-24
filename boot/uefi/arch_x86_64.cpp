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

static inline uint32_t inl(uint16_t port) {
    uint32_t v;
    asm volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
// ACPI PM 計時器：固定 3579545 Hz，24 或 32 位元（只看低 24 位元）。量 20 ms；它不走就回 0
static uint64_t tsc_by_pm_timer(uint16_t port) {
    const uint32_t t0 = inl(port) & 0xFFFFFF;
    const uint64_t c0 = rdtsc();
    for (uint32_t i = 0; i < 2000000; ++i) {
        const uint32_t d = (inl(port) - t0) & 0xFFFFFF;
        if (d >= 71591) return (rdtsc() - c0) * 3579545 / d;
        if (!d && i > 1000) return 0;
    }
    return 0;
}

extern "C" uint64_t zeton_loader_clock_hz(EFI_BOOT_SERVICES* bs, uint32_t pm_timer, const char** how) {
    uint32_t max, a, b, c;
    cpuid(0, max, b, c);
    if (max >= 0x15) {
        cpuid(0x15, a, b, c); // TSC = 晶振 c × b / a；c 是 0 代表晶振頻率沒寫，用量的
        *how = "from CPUID";
        if (a && b && c) return uint64_t(c) * b / a;
    }
    if (pm_timer && pm_timer < 0x10000)
        if (const uint64_t hz = tsc_by_pm_timer(uint16_t(pm_timer))) { *how = "measured with the ACPI timer"; return hz; }
    // Stall 只保證「至少」睡這麼久：MacBook Air 多睡四成，1.4 GHz 量成 2.01 GHz。多量幾次取最小的，還是可能偏高
    *how = "measured with Stall, may be too high";
    uint64_t best = ~0ull;
    for (int i = 0; i < 5; ++i) {
        const uint64_t t = rdtsc();
        bs->Stall(20000);
        const uint64_t d = rdtsc() - t;
        if (d < best) best = d;
    }
    return best * 50;
}
