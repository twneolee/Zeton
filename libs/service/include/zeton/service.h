// Zeton libs/service — 寫一支服務只要三樣東西：一張狀態圖、每個 state 要做的事、main。
//
//   ZT_CHART("z-npud.scxml")                         // 放進執行檔；第一張是主圖，其他的給 <invoke type="scxml">
//   ZT_ENTER(npud, inferencing) { start_npu(); }     // 進入 state，在 <onentry> 之前
//   ZT_EXIT(npud, inferencing) { stop_npu(); }       // 離開 state，在 <onexit> 之後
//   ZT_ON(npud, idle, tensor_ready) { … }            // 走從 idle 出發、事件是 tensor.ready 的轉移
//   int main() { return zt::run(); }                 // 等事件、推動狀態圖，不會回來
//
// 第一個參數是圖名去掉 z-、「-」寫成「_」。事件名稱的「.」「-」也寫成「_」。
// 往來的服務（services.xml 的 <send>，兩個方向都算）起來或死掉時，會收到 peer.up.<名稱>、peer.down.<名稱>。
// 直譯器不在這支程式裡，用 z-init 給的那一份（zeton/scxml/api.h）。
#pragma once
#include <stdint.h>

extern "C" int main(); // freestanding 時編譯器不認得 main

namespace zt {
enum class On : uint8_t { Enter, Exit, Event };
struct Binding {
    const char *module, *state, *event;
    void (*fn)();
    On on;
};
struct ChartText { const char *name, *begin, *end; };

int run();
void poll(void (*fn)(), uint32_t ms); // 每次醒來、而且至少每 ms 毫秒叫一次 fn（不經過狀態圖）。給要一直看東西的服務；main 裡先設好再 run
void post(const char* event);        // 給自己的主圖一個外部事件（字串會抄走）
bool send_parent(const char* event); // 給用 <invoke> 叫起我的那一方
void log(const char* text);
const char* event();                 // 正在處理的事件
// 直接送給別的服務（圖上寫 <send event="…" target="#z-…"/> 也一樣），services.xml 要有 <send to="…"/>。
// 不等對方；false = 清單上沒有這條，或對方來不及收、滿了
bool send(const char* service, const char* event, uint64_t data = 0);
const char* from();                  // 正在處理的事件是哪支服務直接送來的（z-init 蓋的，假冒不了）；"" = 不是別人送的
uint64_t data();                     // 它附帶的數字
} // namespace zt

#define ZT_S_(x) #x
#define ZT_S(x) ZT_S_(x)
#define ZT_C_(a, b) a##b
#define ZT_C(a, b) ZT_C_(a, b)
#define ZT_BIND_(mod, st, ev, kind, id) \
    [[gnu::section(".zeton.text." ZT_S(mod) "." ZT_S(st)), gnu::noinline]] static void ZT_C(zt_fn_, id)(); \
    [[gnu::section("zt_bindings"), gnu::used, gnu::retain]] static constinit const zt::Binding ZT_C(zt_b_, id) = {ZT_S(mod), ZT_S(st), ev, ZT_C(zt_fn_, id), kind}; \
    static void ZT_C(zt_fn_, id)()
#define ZT_ENTER(mod, st) ZT_BIND_(mod, st, "", zt::On::Enter, __COUNTER__)
#define ZT_EXIT(mod, st) ZT_BIND_(mod, st, "", zt::On::Exit, __COUNTER__)
#define ZT_ON(mod, st, ev) ZT_BIND_(mod, st, ZT_S(ev), zt::On::Event, __COUNTER__)

// ZT_CHART_DIR：建置時給，這支服務的原始碼目錄
#define ZT_CHART_(file, id) \
    extern "C" const char ZT_C(zt_chart_begin_, id)[], ZT_C(zt_chart_end_, id)[]; \
    asm(".section .zeton.scxml, \"a\"\n .global zt_chart_begin_" ZT_S(id) "\nzt_chart_begin_" ZT_S(id) ":\n .incbin \"" ZT_CHART_DIR "/" file "\"\n" \
        ".global zt_chart_end_" ZT_S(id) "\nzt_chart_end_" ZT_S(id) ":\n .byte 0\n .previous\n"); \
    [[gnu::section("zt_charts"), gnu::used, gnu::retain]] static constinit const zt::ChartText ZT_C(zt_chart_, id) = {file, ZT_C(zt_chart_begin_, id), ZT_C(zt_chart_end_, id)};
#define ZT_CHART(file) ZT_CHART_(file, __COUNTER__)
