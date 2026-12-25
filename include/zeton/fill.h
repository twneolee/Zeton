// Zeton — 圖上的 <send> 帶什麼：那張圖的 class 裡寫一次 fill()（階段二 §4.2）
//
//   void fill(msg::disk::query& m) { m.disk = number_; }
//
// 送一個有欄位的 event 之前，由走圖的人（libs/service、z-init）呼叫。用的是那一份圖自己的物件，所以同一張圖跑好幾份時號碼不會弄錯。
// 寫了哪些記在 section zt_fills，tools/scxml-check 比對圖：少寫一個就建置失敗。
#pragma once
#include <zeton/messages.h>
#include <zeton/state_action.h>

namespace zt {
struct Fill {
    const char *module, *event;
    zeton::svc::Body (*fn)(void* self);
};
extern "C" [[gnu::weak]] const Fill __start_zt_fills[], __stop_zt_fills[];

struct ClassName { char s[64] = {}; };
template <class T> consteval ClassName class_name() { // 沒有 namespace 的那一段；class 名稱就是圖名（zeton/names.h）
    ClassName o;
    const char* p = __PRETTY_FUNCTION__;              // … [T = zeton::zi::fix]
    const char* from = p;
    while (!(p[0] == 'T' && p[1] == ' ' && p[2] == '=')) ++p;
    for (from = p += 4; *p != ']'; ++p) if (*p == ':') from = p + 1;
    for (size_t n = 0; from + n < p; ++n) o.s[n] = from[n];
    return o;
}
template <class T> inline constexpr ClassName kClassName = class_name<T>();
template <class T, class M> struct FillOf {
    static zeton::svc::Body call(void* self) { M m{}; static_cast<T*>(self)->fill(m); return zeton::svc::pack(m); }
    [[ZT_KEEP_("zt_fills")]] static inline constinit const Fill entry = {kClassName<T>.s, M::kName, &FillOf::call};
};

// 登記 T 寫了的每一個 fill()。zt::run、zt::open、ZT_OBJECT 會做；z-init 的圖自己在載入時叫
template <class T, class... M> const Fill* fills(msg::List<M...>) {
    const Fill* last = nullptr;
    ([&] { if constexpr (requires(T& t, M& m) { t.fill(m); }) last = &FillOf<T, M>::entry; }(), ...);
    return last;
}
template <class T> const Fill* fills() { return fills<T>(msg::WithFields{}); }

inline zeton::svc::Body fill(const char* chart, void* self, const char* event) { // 沒有欄位的 event：空的
    for (const Fill* f = __start_zt_fills; self && f != __stop_zt_fills; ++f) {
        const char *a = f->event, *b = event;
        while (*a && *a == *b) ++a, ++b;
        if (*a == *b && zeton::names::same_module(f->module, chart)) return f->fn(self);
    }
    return {};
}
} // namespace zt

// 服務的 ZT_OBJECT 順便登記它的 fill()（核心用 state_action.h 那個，它不送 event 給別人）
#undef ZT_OBJECT
#define ZT_OBJECT(mod, object) \
    [[gnu::used]] static void ZT_C(zt_fills_, mod)() { zt::fills<mod>(); } \
    [[ZT_KEEP_("zt_objects")]] static constinit const zt::Object ZT_C(zt_object_, mod) = {#mod, &object};
