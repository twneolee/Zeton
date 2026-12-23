// Zeton — cap.cpp 在物件建立、權能消失時呼叫的（core/objects.cpp；主機端測試各自提供）
#pragma once
#include <zeton/cap.h>

namespace zeton::objects {
bool can_create(cap::Type t, uint64_t count);  // 記憶體以外的資源（位址空間編號）夠不夠
void created(cap::CapSlot* s);                 // 記憶體已經清成 0
void removed(const cap::CapSlot& c);           // 一個權能沒了（那一格已經空了）：拿掉它的對映
void destroyed(const cap::CapSlot& c);         // 最後一個權能沒了（CNode 不走這裡）
void moved(cap::CapSlot* s);                   // 權能搬到這一格了
} // namespace zeton::objects
