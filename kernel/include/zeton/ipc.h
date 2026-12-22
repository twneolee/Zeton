// Zeton — IPC（微核心：模組之間唯一的溝通方式）
//
// 設計方向：
//   - 每個模組（service / AI module）擁有一個或多個 Endpoint
//   - 訊息固定大小標頭 + 小型內嵌負載；大資料走共享記憶體授權（grant）
//   - SCXML 狀態圖的 <send> / 外部事件，都會轉成 IPC Message 投遞
#pragma once
#include <stdint.h>

namespace zeton::ipc {

using EndpointId = uint32_t;
constexpr EndpointId kInvalidEndpoint = 0;
constexpr uint32_t kInlinePayload = 96;

struct Message {
    EndpointId from;
    EndpointId to;
    uint32_t event_id;        // 對應 SCXML 事件名稱的雜湊
    uint32_t length;          // payload 有效位元組
    uint8_t payload[kInlinePayload];
};

enum class Status : int32_t { Ok = 0, NoEndpoint = -1, QueueFull = -2, Empty = -3 };

void init();
EndpointId create_endpoint(const char* owner_name);
Status send(const Message& m);
Status receive(EndpointId ep, Message& out);

} // namespace zeton::ipc
