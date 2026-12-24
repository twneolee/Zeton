// Zeton — state 的動作怎麼寫、怎麼登記（設計：階段一 §10.2）。核心和每支服務都用這一份
//
//   ZT_ENTER(kernel, memory) { … }          進入 state（在 <onentry> 之前）      函式 kernel_memory
//   ZT_EXIT(demo, work) { … }               離開 state（在 <onexit> 之後）        函式 demo_work_exit
//   ZT_ON(demo, idle, number_back) { … }    走從 idle 出發、事件是 number.back 的轉移   函式 demo_idle_on_number_back
//   ZT_CHART("z-demo.scxml")                把原文放進執行檔；第一張是主圖
//
// 名稱由圖和 state 決定，不另外取：當機紀錄、GDB、反組譯看到的就是圖上的名稱。同一個 state 綁兩次，編譯就失敗；
// 圖上沒有的，建置時由 tools/scxml-check 擋下來。圖名去掉開頭的 z-，「-」「.」寫成「_」。
// 程式放在 .zeton.text.<圖>.<state>，故障時查得到是哪個 state（zeton/state_section.h）。
#pragma once
#include <stdint.h>

namespace zt {
enum class On : uint8_t { Enter, Exit, Event };
struct Binding {
    const char *module, *state, *event;
    void (*fn)();
    On on;
};
struct ChartText { const char *name, *begin, *end; };
} // namespace zt

#define ZT_S_(x) #x
#define ZT_S(x) ZT_S_(x)
#define ZT_C_(a, b) a##b
#define ZT_C(a, b) ZT_C_(a, b)
#define ZT_BIND_(mod, st, ev, kind, fn) \
    [[gnu::section(".zeton.text." ZT_S(mod) "." ZT_S(st)), gnu::noinline]] static void fn(); \
    [[gnu::section("zt_bindings"), gnu::used, gnu::retain]] static constinit const zt::Binding ZT_C(zt_bind_, fn) = {ZT_S(mod), ZT_S(st), ev, fn, kind}; \
    static void fn()
#define ZT_ENTER(mod, st) ZT_BIND_(mod, st, "", zt::On::Enter, mod##_##st)
#define ZT_EXIT(mod, st) ZT_BIND_(mod, st, "", zt::On::Exit, mod##_##st##_exit)
#define ZT_ON(mod, st, ev) ZT_BIND_(mod, st, ZT_S(ev), zt::On::Event, mod##_##st##_on_##ev)

// ZT_CHART_DIR：建置時給，這支服務的原始碼目錄
#define ZT_CHART_(file, id) \
    extern "C" const char ZT_C(zt_chart_begin_, id)[], ZT_C(zt_chart_end_, id)[]; \
    asm(".section .zeton.scxml, \"a\"\n .global zt_chart_begin_" ZT_S(id) "\nzt_chart_begin_" ZT_S(id) ":\n .incbin \"" ZT_CHART_DIR "/" file "\"\n" \
        ".global zt_chart_end_" ZT_S(id) "\nzt_chart_end_" ZT_S(id) ":\n .byte 0\n .previous\n"); \
    [[gnu::section("zt_charts"), gnu::used, gnu::retain]] static constinit const zt::ChartText ZT_C(zt_chart_, id) = {file, ZT_C(zt_chart_begin_, id), ZT_C(zt_chart_end_, id)};
#define ZT_CHART(file) ZT_CHART_(file, __COUNTER__)

// 動作不是 void() 的（loader 要回傳事件、z-init 要知道是哪支服務），用表登記，名稱照同一個規則：
//   #define ACTIONS(X) X(banner) X(graphics)
//   ZT_STATE_LIST(loader, ACTIONS)          記在執行檔裡，建置時由 scxml-check --table 和圖比對
//   {#st, loader_##st}                      表的每一列
#define ZT_LIST_ITEM_(st) " " #st
#define ZT_STATE_LIST(mod, LIST) extern "C" [[gnu::used]] constinit const char ZT_C(zt_state_list_, mod)[] = "ZT_STATES:" ZT_S(mod) LIST(ZT_LIST_ITEM_) ";";
