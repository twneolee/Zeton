// Zeton — 執行期 state 位址查詢（讀取開機模組 kernel.statemap）
#pragma once
#include <zeton/boot_info.h>
#include <zeton/statemap.h>

namespace zeton::statemap {

bool init(const BootInfo& bi);              // 找不到 / 格式錯誤回傳 false（kernel 照常開機）
uint32_t count();
const StatemapEntry* entry(uint32_t index);
const StatemapEntry* find(uint64_t addr);   // 位址落在哪個 state 的 section；沒有回傳 nullptr
void describe(uint64_t addr);               // 印出 "net.dhcp (text) +0x12" 之類的說明

} // namespace zeton::statemap
