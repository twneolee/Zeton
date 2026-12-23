// Zeton — 核心日誌（早期主控台輸出）
#pragma once
#include <stdint.h>

namespace zeton::klog {

void puts(const char* s);
void hex(uint64_t v);
void dec(uint64_t v);
void line(const char* tag, const char* msg);
void reg(int i, const char* name, uint64_t v); // 印暫存器：第 i 個，三個一行

} // namespace zeton::klog
