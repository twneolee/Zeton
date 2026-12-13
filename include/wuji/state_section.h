// NovaOS — 每個 SCXML state 對映自己的程式 / 資料 section
//
// 命名慣例（ELF section 名稱）：
//   .wuji.text.<module>.<state>    該 state 的動作程式（onentry / onexit / transition 呼叫的函式）
//   .wuji.data.<module>.<state>    該 state 私有的暫存資料（離開 state 後不保證保留）
//   .wuji.model.<module>           模組的 datamodel：跨 state 保存、共用的資料（對應 SCXML <datamodel>）
//
// linker script 不收這些名稱，連結器會把每個名稱各自輸出成一個 section（orphan section），
// 所以最終 kernel.elf 的 section 表裡每個 state 都有自己的位址範圍。
// 建置後 tools/statemap 讀這張表，產生 kernel.statemap（state ↔ 位址範圍），
// 交給 kernel 做故障定位：例外時由 PC / 存取位址查出是哪個模組的哪個 state。
//
// 用法：
//   WUJI_STATE_DATA(net, dhcp)  static uint32_t xid;
//   WUJI_STATE_TEXT(net, dhcp)  void dhcp_onentry() { ... }
//   WUJI_MODEL(net)             static Ipv4 address;   // DHCP 拿到的 IP 要跨 state 保存
//
// 注意：
//   - 模組與 state 名稱只能用 [A-Za-z0-9_]，與 .scxml 的 id 相同（id 含 '-' 時改用 '_'）
//   - 多個 state 共用的輔助函式不要標記，放在一般 .text
//   - 要被 SCXML 以名稱呼叫的函式加 WUJI_KEEP，避免 --gc-sections 刪除
#pragma once

#define WUJI_STR_(x) #x
#define WUJI_STR(x) WUJI_STR_(x)

#define WUJI_STATE_TEXT(mod, st) __attribute__((section(".wuji.text." WUJI_STR(mod) "." WUJI_STR(st)), noinline))
#define WUJI_STATE_DATA(mod, st) __attribute__((section(".wuji.data." WUJI_STR(mod) "." WUJI_STR(st))))
#define WUJI_MODEL(mod) __attribute__((section(".wuji.model." WUJI_STR(mod))))
#define WUJI_KEEP __attribute__((used, retain))

// ---- state 動作綁定 ----
// 進入 <模組>.<state> 時由 SCXML 直譯器呼叫 fn（在 onentry 之前）。
// 登記表放在 section "wuji_actions"，kernel 用 __start_wuji_actions / __stop_wuji_actions 走訪，
// 新增動作不需要改任何中央清單。
//   WUJI_STATE_ACTION(kernel, ipc, st_ipc)
namespace wuji {
struct StateAction {
    const char* module;
    const char* state;
    void (*fn)();
};
} // namespace wuji

#define WUJI_CAT_(a, b) a##b
#define WUJI_CAT(a, b) WUJI_CAT_(a, b)
#define WUJI_STATE_ACTION(mod, st, fn) \
    __attribute__((section("wuji_actions"), used, retain)) \
    static const ::wuji::StateAction WUJI_CAT(wuji_action_, __LINE__) = {WUJI_STR(mod), WUJI_STR(st), fn};
