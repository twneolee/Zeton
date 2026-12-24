// Zeton — 測試用的工具（selftest.cpp）
#pragma once
#include <stdint.h>

namespace zeton::selftest {
void survived();                 // 該故障卻沒有
// 寫這個位址。一定要展開在呼叫的 state 裡：故障的位置才指得出是哪個 state
[[gnu::always_inline]] inline void poke(uint64_t va) { *reinterpret_cast<volatile uint32_t*>(va) = 0; }
void* code();                    // 資料區裡的一條「返回」指令
uint64_t eat_stack(uint64_t n);  // 遞迴 n 層
const char* caps_check();        // 在真的 RAM 上切、複製、撤銷權能。nullptr = 都對
} // namespace zeton::selftest
