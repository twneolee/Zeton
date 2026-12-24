// Zeton — 核心日誌（早期主控台輸出）
#pragma once
#include <stdint.h>
#include <zeton/abi.h>
#include <zeton/logbox.h>

namespace zeton::klog {

// 這一段印完以前不讓 z-init 插進來：bdm 是最低優先權，一行分好幾次印會被切成兩半
struct Whole {
    bool on;
    Whole();
    ~Whole();
};


// 每個字送到：序列埠、logbox（有的話）、螢幕（實機除錯時，或停機以後）
void puts(const char* s);
void putc(char c);
void hex(uint64_t v);
void dec(uint64_t v);
void line(const char* tag, const char* msg);
void reg(int i, const char* name, uint64_t v); // 印暫存器：第 i 個，三個一行

void flush();                                // 沒有人負責印時，把還沒印的印到序列埠

abi::HostMail& mail();                       // 轉給 z-debugd 的主機命令，和日誌控制頁同一頁（bdm.cpp）
void reclaim();                              // 從現在起核心自己印，不管 z-debugd 在不在
uint64_t share();                            // 日誌環的實體位址（abi::kKlogPages 頁），交給 z-init
void attach(LogBox* box, uint64_t clock_hz); // 開始寫進 logbox；換位址時再呼叫一次
bool collecting();                           // 有 logbox：這次開機是為了收日誌
void file_only(bool on);                     // 只寫進 logbox：很長、只有事後才看的東西
void to_screen();                            // 從現在起也印在螢幕上，先補印最近的
[[noreturn]] void die();                     // 停機：把最近的日誌印在螢幕上；有 logbox 就等 20 秒再重開機
void finish();                               // 正常開到最後，重開機讓 loader 存日誌。沒辦法重開機時會回來

} // namespace zeton::klog
