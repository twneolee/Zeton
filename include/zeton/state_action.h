// Zeton — 一張圖 = 一個 class = 一個檔案（設計：階段一 §10.2）。核心、loader、z-init 和每支服務都用這一份
//
//   ZT_CHART("z-demo.scxml")                          // 把原文放進執行檔；第一張是主圖
//   class demo {                                      // class 名稱 = 圖名去掉開頭的 z-，「-」寫成「_」
//       int count = 0;                                // 這張圖自己的資料
//     public:
//       ZT_ENTER(demo, work) { … }                    // 進入 state（在 <onentry> 之前）      demo::work()
//       ZT_EXIT(demo, work) { … }                     // 離開 state（在 <onexit> 之後）        demo::work_exit()
//       ZT_ON(demo, idle, number_back) { … }          // 走從 idle 出發、事件是 number_back 的轉移   demo::idle_on_number_back()
//   };
//
// 名稱由圖和 state 決定，不另外取：當機紀錄、GDB、反組譯看到的就是圖上的名稱。同一個 state 綁兩次，編譯就失敗；
// 圖上沒有的、state 用了 C++ 保留字的，建置時由 tools/scxml-check 擋下來。
// 函式要什麼 event 自己決定；別的 class 只能當工具呼叫，不送 event、不換 state。
// 程式放在 .zeton.text.<圖>.<state>，故障時查得到是哪個 state（zeton/state_section.h）。
#pragma once
#include <stdint.h>
#include <zeton/names.h>

namespace zt {
enum class On : uint8_t { Enter, Exit, Event };
struct Binding {
    const char *module, *state, *event;
    void (*fn)(void* self);          // self = 這張圖的物件：同一張圖可以有好幾份（z-service 每支服務一份）
    On on;
};
struct ChartText { const char *name, *begin, *end; };
} // namespace zt

#define ZT_S_(x) #x
#define ZT_S(x) ZT_S_(x)
#define ZT_C_(a, b) a##b
#define ZT_C(a, b) ZT_C_(a, b)

// UEFI 程式（ZT_UEFI）：不分 state 的 section（沒有人查）；PE 的指標要重定位，scxml-check 讀不懂，所以另外留一段文字給它
#if defined(ZT_UEFI)
#define ZT_TEXT_(mod, st)
#define ZT_MARK_(mod, st, fn) [[gnu::used]] static inline constinit const char ZT_C(zt_mark_, fn)[] = "ZT_STATES:" ZT_S(mod) " " ZT_S(st) ";";
#else
#define ZT_TEXT_(mod, st) [[gnu::section(".zeton.text." ZT_S(mod) "." ZT_S(st)), gnu::noinline]]
#define ZT_MARK_(mod, st, fn)
#endif

// 登記表：ELF 由連結器給頭尾（__start_／__stop_）；PE 沒有，靠 $ 後面的字母排序，自己放頭尾
#if defined(_WIN32)
#define ZT_KEEP_(sec) gnu::section(sec), gnu::used
#define ZT_BINDINGS_ ".ztb$m"
namespace zt {
[[ZT_KEEP_(".ztb$a")]] inline constinit const Binding kFirst{};
[[ZT_KEEP_(".ztb$z")]] inline constinit const Binding kLast{};
inline const Binding* bindings_begin() { return &kFirst + 1; }
inline const Binding* bindings_end() { return &kLast; }
} // namespace zt
#else
#define ZT_KEEP_(sec) gnu::section(sec), gnu::used, gnu::retain
#define ZT_BINDINGS_ "zt_bindings"
extern "C" [[gnu::weak]] const zt::Binding __start_zt_bindings[], __stop_zt_bindings[]; // 一個動作都沒綁也可以
namespace zt {
inline const Binding* bindings_begin() { return __start_zt_bindings; }
inline const Binding* bindings_end() { return __stop_zt_bindings; }
} // namespace zt
#endif

namespace zt {
// 一張圖的物件（那個 class 的），執行動作時當 self。用 ZT_OBJECT 登記；不用全域建構子（.init_array 可寫，會讓唯讀區排錯位置）
struct Object {
    const char* module;
    void* self;
};
// 這張圖走到這一步要執行的動作，一個一個交給 f
template <class F> void each_action(const char* chart, On on, const char* state, const char* event, F f) {
    auto eq = [](const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; };
    for (const Binding *b = bindings_begin(), *end = bindings_end(); b != end; ++b)
        if (b->on == on && zeton::names::same_module(b->module, chart) && eq(b->state, state) && (on != On::Event || (event && zeton::names::same_event(b->event, event)))) f(*b);
}
} // namespace zt

#define ZT_BIND_(mod, st, ev, kind, fn) \
    ZT_MARK_(mod, st, fn) \
    static void ZT_C(zt_call_, fn)(void* self) { static_cast<mod*>(self)->fn(); } \
    [[ZT_KEEP_(ZT_BINDINGS_)]] static inline constinit const zt::Binding ZT_C(zt_bind_, fn) = {ZT_S(mod), ZT_S(st), ev, ZT_C(zt_call_, fn), kind}; \
    ZT_TEXT_(mod, st) void fn()
#define ZT_ENTER(mod, st) ZT_BIND_(mod, st, "", zt::On::Enter, st)
#define ZT_EXIT(mod, st) ZT_BIND_(mod, st, "", zt::On::Exit, st##_exit)
#define ZT_ON(mod, st, ev) ZT_BIND_(mod, st, ZT_S(ev), zt::On::Event, st##_on_##ev)

#define ZT_OBJECT(mod, object) [[ZT_KEEP_("zt_objects")]] static constinit const zt::Object ZT_C(zt_object_, mod) = {#mod, &object};

// 標籤只在這個檔裡看得到（沒有 .global）：一支程式的圖可以分在好幾個檔
// ZT_CHART_DIR：建置時給，這支服務的原始碼目錄
#define ZT_CHART_(file, id) \
    extern "C" const char ZT_C(zt_chart_begin_, id)[], ZT_C(zt_chart_end_, id)[]; \
    asm(".section .zeton.scxml, \"a\"\nzt_chart_begin_" ZT_S(id) ":\n .incbin \"" ZT_CHART_DIR "/" file "\"\n" \
        "zt_chart_end_" ZT_S(id) ":\n .byte 0\n .previous\n"); \
    [[gnu::section("zt_charts"), gnu::used, gnu::retain]] static constinit const zt::ChartText ZT_C(zt_chart_, id) = {file, ZT_C(zt_chart_begin_, id), ZT_C(zt_chart_end_, id)};
#define ZT_CHART(file) ZT_CHART_(file, __COUNTER__)
