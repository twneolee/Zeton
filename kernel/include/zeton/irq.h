// Zeton — 把裝置中斷交給使用者空間（設計 §6.3）
//
// 中斷來了：核心遮住那條線、對綁定的 Notification 發訊號；驅動處理完呼叫 IrqAck 才放開。
// 驅動當掉時線一直遮著，不會拖垮系統。IrqHandler 權能全部消失後，線收回來（主控台那條還給 bdm）。
//
// 驅動要照「讀乾淨 → Ack → 再讀一次」的順序：上緣觸發的線（x86 的 0–15）遮著時來的中斷會不見。
#pragma once
#include <zeton/cap.h>

namespace zeton::irq {

constexpr uint32_t kMax = 1024;

cap::Status get(cap::CapSlot* control, uint64_t irq, cap::CapSlot* dst);
cap::Status get_msi(cap::CapSlot* control, cap::CapSlot* dst, uint64_t& addr, uint32_t& data); // 找一個沒人用的
cap::Status bind(uint32_t irq, cap::CapSlot* ntfn, uint64_t bits);
cap::Status ack(uint32_t irq);
bool fired(uint32_t irq);       // trap::irq 呼叫；false = 沒有交給使用者空間
void released(uint32_t irq);    // 最後一個 IrqHandler 沒了

} // namespace zeton::irq
