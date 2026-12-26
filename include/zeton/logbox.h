// Zeton — 重開機後還讀得到的日誌（實機除錯用；loader、kernel 共用）
//
// ESP 上有 \Zeton\logs 這個目錄時才會用。loader 在固定的幾個實體位址裡挑一塊 2 MiB 的 RAM，當成名叫 "logbox" 的
// 開機模組交給 kernel；loader 和 kernel 的每一行日誌都寫進去，馬上從 cache 寫回 RAM。機器重開（不斷電）後，
// loader 在同樣的位址找到它，寫成 \Zeton\logs\log-NN.txt。
// RAM 在重開機後還留著是多數機器的實際行為，不是規格保證的；斷電就沒有了。
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <zeton/boot_info.h>

namespace zeton {

constexpr uint64_t kLogBoxMagic = 0x584F42474F4C545Aull; // "ZTLOGBOX"
constexpr uint32_t kLogBoxVersion = 1;
constexpr uint64_t kLogBoxBytes = 2ull << 20;            // 整塊 2 MiB 對齊：正式頁表用一個大頁
constexpr uint32_t kLogBoxText = 512u << 10;             // 滿了從頭蓋掉最舊的
constexpr const char* kLogBoxModule = "logbox";

enum class LogState : uint32_t {
    Loader = 1,  // loader 還沒交接，或 kernel 一個字都還沒寫
    Kernel,      // kernel 在跑
    Idle,        // 開到 idle，自己重開機來存日誌
    Crashed,
};

struct LogBox {
    uint64_t magic;
    uint32_t version;
    LogState state;
    uint64_t written;      // 一共寫過幾個字
    uint64_t check;        // ~written：RAM 沒留住時幾乎不可能剛好對
    uint8_t _pad[32];
    char text[kLogBoxText];
};
static_assert(offsetof(LogBox, text) == 64 && sizeof(LogBox) <= kLogBoxBytes);

// magic 只看後半：MacBook Air 2014 的韌體重開機時把最前面 4 bytes 寫成 0xA5A5A5A5，後面的都還在（2026-12-25 實機）
inline bool logbox_valid(const LogBox* b) {
    return b->magic >> 32 == kLogBoxMagic >> 32 && b->version == kLogBoxVersion && b->check == ~b->written &&
           b->state >= LogState::Loader && b->state <= LogState::Crashed;
}

// 開機模組裡的 logbox（實體位址）；0 = 沒有。early.cpp 在開分頁前也用，所以不能靠全域變數
inline uint64_t find_logbox(const BootInfo& bi) {
    for (uint32_t i = 0; i < bi.boot_module_count && i < kMaxAllModules; ++i) {
        const BootModule& m = boot_module(bi, i);
        const char* n = m.name;
        if (n[0] == 'l' && n[1] == 'o' && n[2] == 'g' && n[3] == 'b' && n[4] == 'o' && n[5] == 'x' && !n[6] &&
            m.size == kLogBoxBytes && !(m.base & (kLogBoxBytes - 1))) return m.base;
    }
    return 0;
}

// 從 cache 寫回 RAM：重開機時 CPU 會直接丟掉 cache 的內容
inline void logbox_flush([[maybe_unused]] const void* p, [[maybe_unused]] size_t n) {
#if defined(__x86_64__)
    auto a = reinterpret_cast<uintptr_t>(p) & ~uintptr_t(63);
    for (; a < reinterpret_cast<uintptr_t>(p) + n; a += 64) asm volatile("clflush (%0)" ::"r"(a) : "memory");
    asm volatile("mfence" ::: "memory");
#elif defined(__aarch64__)
    auto a = reinterpret_cast<uintptr_t>(p) & ~uintptr_t(15); // 最小的 cache line 是 16 bytes
    for (; a < reinterpret_cast<uintptr_t>(p) + n; a += 16) asm volatile("dc cvac, %0" ::"r"(a) : "memory");
    asm volatile("dsb sy" ::: "memory");
#endif // RISC-V：基本指令集沒有寫回 cache 的指令
}

inline void logbox_init(LogBox* b) {
    b->version = kLogBoxVersion;
    b->state = LogState::Loader;
    b->written = 0;
    b->check = ~0ull;
    b->magic = kLogBoxMagic;
    logbox_flush(b, 64);
}

inline void logbox_state(LogBox* b, LogState s) {
    b->state = s;
    logbox_flush(b, 64);
}

inline void logbox_write(LogBox* b, const char* s, size_t n) {
    for (size_t i = 0; i < n;) {
        uint64_t at = b->written % kLogBoxText;
        size_t k = 0;
        for (; i < n && at + k < kLogBoxText; ++i, ++k) b->text[at + k] = s[i];
        logbox_flush(b->text + at, k); // 先內容、再長度：中途重開機最多少最後幾個字
        b->written += k;
        b->check = ~b->written;
    }
    logbox_flush(b, 64);
}

} // namespace zeton
