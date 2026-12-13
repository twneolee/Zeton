// NovaOS — 每個 SCXML state 對映自己的程式 / 資料 section
//
// 命名慣例（ELF section 名稱）：
//   .nova.text.<module>.<state>    該 state 的動作程式（onentry / onexit / transition 呼叫的函式）
//   .nova.data.<module>.<state>    該 state 私有的暫存資料（離開 state 後不保證保留）
//   .nova.model.<module>           模組的 datamodel：跨 state 保存、共用的資料（對應 SCXML <datamodel>）
//
// linker script 不收這些名稱，連結器會把每個名稱各自輸出成一個 section（orphan section），
// 所以最終 kernel.elf 的 section 表裡每個 state 都有自己的位址範圍。
// 建置後 tools/statemap 讀這張表，產生 kernel.statemap（state ↔ 位址範圍），
// 交給 kernel 做故障定位：例外時由 PC / 存取位址查出是哪個模組的哪個 state。
//
// 用法：
//   NOVA_STATE_DATA(net, dhcp)  static uint32_t xid;
//   NOVA_STATE_TEXT(net, dhcp)  void dhcp_onentry() { ... }
//   NOVA_MODEL(net)             static Ipv4 address;   // DHCP 拿到的 IP 要跨 state 保存
//
// 注意：
//   - 模組與 state 名稱只能用 [A-Za-z0-9_]，與 .scxml 的 id 相同（id 含 '-' 時改用 '_'）
//   - 多個 state 共用的輔助函式不要標記，放在一般 .text
//   - 要被 SCXML 以名稱呼叫的函式加 NOVA_KEEP，避免 --gc-sections 刪除
#pragma once

#define NOVA_STR_(x) #x
#define NOVA_STR(x) NOVA_STR_(x)

#define NOVA_STATE_TEXT(mod, st) __attribute__((section(".nova.text." NOVA_STR(mod) "." NOVA_STR(st)), noinline))
#define NOVA_STATE_DATA(mod, st) __attribute__((section(".nova.data." NOVA_STR(mod) "." NOVA_STR(st))))
#define NOVA_MODEL(mod) __attribute__((section(".nova.model." NOVA_STR(mod))))
#define NOVA_KEEP __attribute__((used, retain))

// ---- state 動作綁定 ----
// 進入 <模組>.<state> 時由 SCXML 直譯器呼叫 fn（在 onentry 之前）。
// 登記表放在 section "nova_actions"，kernel 用 __start_nova_actions / __stop_nova_actions 走訪，
// 新增動作不需要改任何中央清單。
//   NOVA_STATE_ACTION(kernel, ipc, st_ipc)
namespace nova {
struct StateAction {
    const char* module;
    const char* state;
    void (*fn)();
};
} // namespace nova

#define NOVA_CAT_(a, b) a##b
#define NOVA_CAT(a, b) NOVA_CAT_(a, b)
#define NOVA_STATE_ACTION(mod, st, fn) \
    __attribute__((section("nova_actions"), used, retain)) \
    static const ::nova::StateAction NOVA_CAT(nova_action_, __LINE__) = {NOVA_STR(mod), NOVA_STR(st), fn};
