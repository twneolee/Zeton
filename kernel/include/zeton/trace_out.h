// Zeton — 輸出 SCXML trace 紀錄到 trace 裝置（沒有裝置時全部是空操作）。只有開發版有；出貨版這些都是空的，核心裡找不到
#pragma once
#include <zeton/boot_info.h>
#include <zeton/scxml/chart.h>
#include <zeton/trace.h>

namespace zeton::trace {

#ifdef ZETON_RELEASE
inline void init(const BootInfo&) {}
constexpr bool enabled() { return false; }
inline void release() {}
inline void chart_register(int, const void*, uint32_t, const char*) {}
inline void chart_event(int, scxml::Trace, uint16_t, uint16_t, const char*) {}
#else
void init(const BootInfo& bi);
bool enabled();
void release();                      // 開機完成：裝置交給 z-debugd，核心不再寫
void chart_register(int chart, const void* text, uint32_t size, const char* name);
void chart_event(int chart, scxml::Trace type, uint16_t a, uint16_t b, const char* text);

// 主機命令信箱
struct HostCommand {
    Command cmd;
    const char* module;   // payload 第一段
    const char* body;     // payload 第二段（Reload：SCXML 原文，Event：事件名稱），存在 kheap
    uint32_t body_len;
};
bool poll_command(HostCommand& out); // 有命令時讀出並回傳 true
void ack(Ack code);
#endif

} // namespace zeton::trace
