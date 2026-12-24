// Zeton — 每個 SCXML state 對映自己的程式 / 資料 section
//
// 命名慣例（ELF section 名稱）：
//   .zeton.text.<module>.<state>    該 state 的動作程式（onentry / onexit / transition 呼叫的函式）
//   .zeton.data.<module>.<state>    該 state 私有的暫存資料（離開 state 後不保證保留）
//   .zeton.model.<module>           模組的 datamodel：跨 state 保存、共用的資料（對應 SCXML <datamodel>）
//
// linker script 不收這些名稱，連結器會把每個名稱各自輸出成一個 section（orphan section），
// 所以最終 kernel.elf 的 section 表裡每個 state 都有自己的位址範圍。
// 建置後 tools/statemap 讀這張表，產生 kernel.statemap（state ↔ 位址範圍），
// 交給 kernel 做故障定位：例外時由 PC / 存取位址查出是哪個模組的哪個 state。
//
// 用法：
//   ZETON_STATE_DATA(net, dhcp)  static uint32_t xid;
//   ZETON_STATE_TEXT(net, dhcp)  void parse_offer() { ... }   // 只給這個 state 用的輔助函式。動作本身用 zeton/state_action.h 的 ZT_ENTER…
//   ZETON_MODEL(net)             static Ipv4 address;   // DHCP 拿到的 IP 要跨 state 保存
//
// 注意：
//   - 模組與 state 名稱只能用 [A-Za-z0-9_]，與 .scxml 的 id 相同（id 含 '-' 時改用 '_'）
//   - 多個 state 共用的輔助函式不要標記，放在一般 .text
//   - 要被 SCXML 以名稱呼叫的函式加 ZETON_KEEP，避免 --gc-sections 刪除
#pragma once

#define ZETON_STR_(x) #x
#define ZETON_STR(x) ZETON_STR_(x)

#define ZETON_STATE_TEXT(mod, st) __attribute__((section(".zeton.text." ZETON_STR(mod) "." ZETON_STR(st)), noinline))
#define ZETON_STATE_DATA(mod, st) __attribute__((section(".zeton.data." ZETON_STR(mod) "." ZETON_STR(st))))
#define ZETON_MODEL(mod) __attribute__((section(".zeton.model." ZETON_STR(mod))))
#define ZETON_KEEP __attribute__((used, retain))
