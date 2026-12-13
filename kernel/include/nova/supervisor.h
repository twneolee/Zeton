// NovaOS — AI supervisor（第一版：規則式）
//
// 接收模組送給 "#_supervisor" 的事件（例如 gfx 的 supervisor.fault），然後：
//   1. 記錄故障（module::report_fault）
//   2. 交給目前負責監控的 AI 模組：balancer 在 a_monitors → monitor-a，在 b_monitors → monitor-b
//      送 module.fault（監控模組進入 diagnosing）
//   3. 診斷：同一模組故障次數 ≤ kMaxRepairs → 修復＝重新載入最後一份正常的狀態圖，
//      依序送 fix.ready、module.reloaded；超過次數 → 送 fix.unknown（監控模組進入 training：缺少能力時自我訓練）
// 之後把第 3 步換成真正的 AI 模型；介面（事件）不變。
#pragma once

namespace nova::supervisor {

constexpr unsigned kMaxRepairs = 3;

// 由狀態圖的 <send target="#_supervisor"> 呼叫：只排入佇列（送出者此時還在執行中，不能立刻重新載入它）
void on_event(int from_chart, const char* event);
// 由 module::run_pending 在所有狀態圖都穩定後呼叫；有處理事件回傳 true
bool process();

} // namespace nova::supervisor
