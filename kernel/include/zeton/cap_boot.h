#pragma once
#include <zeton/boot_info.h>

namespace zeton::cap {
// 建 g_root.root_cnode，把剩下的 RAM 變成 Untyped 放進去。false = 沒有記憶體可交
bool boot_init(const BootInfo& bi);
} // namespace zeton::cap
