// Zeton UEFI Loader — 內部共用宣告
#pragma once

#include "efi.h"
#include <zeton/boot_info.h>
#include <zeton/logbox.h>

// 目標架構：0 = x86_64、1 = aarch64、2 = riscv64（與 BootInfo::arch 相同）
// 主機端測試（test/host）用 -DZETON_LOADER_TEST=<編號> 假裝成某個架構
#if defined(ZETON_LOADER_TEST)
#define ZETON_LOADER_ARCH ZETON_LOADER_TEST
#elif defined(__x86_64__)
#define ZETON_LOADER_ARCH 0
#elif defined(__aarch64__)
#define ZETON_LOADER_ARCH 1
#elif defined(__riscv) && __riscv_xlen == 64
#define ZETON_LOADER_ARCH 2
#else
#error "Zeton UEFI loader：不支援的架構"
#endif

namespace uefi {

using namespace zeton;

constexpr const char* kVersion = "0.2";

#if ZETON_LOADER_ARCH == 0
constexpr uint32_t kArchId = 0;
constexpr uint16_t kElfMachine = 62;   // EM_X86_64
constexpr const char* kArchName = "x86_64";
#elif ZETON_LOADER_ARCH == 1
constexpr uint32_t kArchId = 1;
constexpr uint16_t kElfMachine = 183;  // EM_AARCH64
constexpr const char* kArchName = "aarch64";
#else
constexpr uint32_t kArchId = 2;
constexpr uint16_t kElfMachine = 243;  // EM_RISCV
constexpr const char* kArchName = "riscv64";
#endif

// ---- 交接（arch_<arch>.cpp / .S）----
// ExitBootServices 之後呼叫、不會回來。ranges：kernel 會讀到、loader 寫過的記憶體
// （kernel 映像、BootInfo、開機模組）；aarch64 關 MMU 前要把這些範圍的 D-cache 寫回記憶體。
struct Range {
    uint64_t base;
    uint64_t size;
};
} // namespace uefi
extern "C" [[noreturn]] void zeton_loader_handoff(uint64_t entry, zeton::BootInfo* bi, const uefi::Range* ranges,
                                                 uint32_t count);
// 計時器頻率：x86 量 TSC（CPUID 15h → ACPI PM 計時器 → Stall；how = 用了哪一種）、aarch64 讀 CNTFRQ_EL0、riscv64 回 0（表格裡才有）
extern "C" uint64_t zeton_loader_clock_hz(EFI_BOOT_SERVICES* bs, uint32_t pm_timer, const char** how);
namespace uefi {

// ---- 日誌（console.cpp）----
// 送到：序列埠（有 EFI_SERIAL_IO_PROTOCOL 時）、ConOut（文字模式時）、開機畫面下方的日誌區
void log_init(EFI_SYSTEM_TABLE* st);
void log_use_conout(bool on);          // 圖形畫面開啟後關掉 ConOut，免得文字蓋到畫面上
void log_boot_services_exited();       // 之後只剩開機畫面能顯示
void log_attach(LogBox* box);          // 之後每一行也寫進去；先補上到目前為止的
const char* log_last();                // 最後一行日誌

class Line {
public:
    Line& s(const char* ascii);
    Line& w(const CHAR16* text);       // 非 ASCII 字元換成 '?'
    Line& c(char ch);
    Line& hex(uint64_t v);
    Line& dec(uint64_t v);
    Line& bytes(uint64_t n);           // 1234 bytes / 12 KiB / 3.4 MiB
    void end();                        // 送出一行
    const char* text() { buf_[n_] = 0; return buf_; }

private:
    char buf_[200] = {};
    int n_ = 0;
};
inline Line log() { return Line(); }

// ---- 開機畫面（splash.cpp）----
namespace splash {
enum class Node : uint8_t { Pending, Active, Done, Failed };
bool init(const Framebuffer& fb);      // 不能用（沒有 GOP、PixelBitMask…）回傳 false
bool active();
void off();                             // 之後的都不畫（離開韌體以後），只剩 note
// 畫底圖：背景、太極圖示、「無極」、流程列（每個 loader.scxml 的 state 一個節點）
void draw(int node_count, const char* footer);
void node(int index, Node state, const char* name);   // 更新節點；Active 時 name 顯示在流程列下方
void status(const char* text, uint32_t rgb = 0x8FA8C2); // 目前動作的說明
void log_line(const char* text);       // 最下面的捲動日誌
void fail(const char* message);
void note(int row, const char* text);    // 畫面最上面的第 row 行，靠左、深色底（除錯用，會蓋掉圖示）
// 開機管理程式的選單：畫在流程列下方的區域（取代 state 名稱與狀態列），sel 反白；hint 在最下面一行
void menu(const char* const* items, int count, int sel, const char* hint);
} // namespace splash

// ---- 小工具 ----
inline bool str_eq(const char* a, const char* b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}
inline uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); }

} // namespace uefi
