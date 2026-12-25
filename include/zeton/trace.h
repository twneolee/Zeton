// Zeton — SCXML trace 裝置協定（kernel 寫、模擬器讀）
//
// 裝置位置由 BootInfo 的記憶體地圖提供（MemoryType::TraceDevice），沒有就不輸出。
// 暫存器（kernel → 主機：trace 紀錄）：
//   +0x0  DATA    寫入 1 byte，附加到目前的紀錄
//   +0x4  COMMIT  寫入任意值，送出目前的紀錄
// 暫存器（主機 → guest：命令信箱，沒有中斷；開機時 bdm 看，z-init 起來以後 z-debugd 看）：
//   +0x08 CMD      讀：0 無、1 Reload、2 Event
//   +0x0C LEN      讀：payload 長度
//   +0x10 PAYLOAD  讀：依序讀出 payload 的下一個 byte
//   +0x14 ACK      寫：處理結果（0 成功、其他失敗），寫入後信箱清空
// 名稱是 kernel（開機時）或服務。給服務的還可以用：
//   CMD：3 SetStop、4 ClearStop（內容是空的 = 全部清掉）、5 Continue（內容不看）
//   SetStop、ClearStop 的內容：種類 1 byte（'1' 事件、'2' 離開、'3' 轉移、'4' 進入、'5' 可執行動作，和 svc::Stop 相同）＋名稱，空的 = 每一個
// payload：模組名稱 '\0' 內容（Reload：新的 SCXML 原文；Event：事件名稱）
//
// 紀錄（小端序）：
//   [0] type  [1] chart（模組編號）
//   Register    : u64 SCXML 原文的實體位址、u32 長度、名稱（其餘 bytes）
//                 → 模擬器直接從 RAM 讀原文、建立同樣編號的狀態樹
//   Event       : u8 kind（0 外部、1 內部、2 平台）、事件名稱；帶著內容的（只有服務有）後面再接 '\0' 和「disk=1, times=3」這樣的文字，欄位名稱見 zeton/messages.xml
//   Transition  : u16 來源 state 編號、u16 在來源中的序號、觸發事件名稱
//   Enter / Exit: u16 state 編號
//   Error       : 訊息
//   Exec        : u16 可執行元素編號（文件順序，從 0 起；即將執行它）
//   Stopped     : 只有服務有。u8 種類（svc::Stop）、正在處理的事件：停在停點，等 Continue
// state 編號：<scxml> 根 = 0，其餘依文件前序（libs/scxml 與 emulator 的 JS 直譯器相同）
#pragma once
#include <stdint.h>

namespace zeton::trace {

enum class Type : uint8_t { Register = 1, Event = 2, Transition = 3, Enter = 4, Exit = 5, Error = 6, Exec = 7, Stopped = 8 };

constexpr uint32_t kDataReg = 0x0;
constexpr uint32_t kCommitReg = 0x4;
constexpr uint32_t kCmdReg = 0x08;
constexpr uint32_t kLenReg = 0x0C;
constexpr uint32_t kPayloadReg = 0x10;
constexpr uint32_t kAckReg = 0x14;

enum class Command : uint32_t { None = 0, Reload = 1, Event = 2, SetStop = 3, ClearStop = 4, Continue = 5 };
enum class Ack : uint32_t { Ok = 0, BadRequest = 1, NoModule = 2, LoadFailed = 3, Full = 4, Denied = 5, Busy = 6, Running = 7 }; // 停點滿了；z-init、z-debugd 不能停；GDB 正在用；它沒有停著

} // namespace zeton::trace
