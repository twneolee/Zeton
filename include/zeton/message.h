// Zeton — 服務之間的 event 帶的資料（階段二 §4.2）。定義在 zeton/msg/*.proto，tools/messages 產生 zeton/messages.h（msg::…）
//
// 像 protobuf：只能在最後面加欄位。收的先整個清成 0，再抄自己認得、對方也有給的部分，所以新舊兩邊可以互送，不用一起重新 build。
// 對方不可信：size 超過 40 整筆不收（svc::pop），數字的範圍由收的函式檢查。
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace zeton::svc {
constexpr uint32_t kBodyMax = 40;
struct Body {                             // 一個 event 的內容。size 後面的一定是 0
    alignas(8) uint8_t b[kBodyMax] = {};
    uint8_t size = 0;
};
// 每種 msg::X 有 kName（event 名稱）、kSize（到最後一個欄位為止，不含結尾的空位：那裡以後可能放新欄位）、fields（逐一走過欄位）
template <class M> Body pack(const M& m) {
    Body o;
    o.size = M::kSize;
    M::fields(m, [&](const auto& v, uint32_t at) { for (uint32_t i = 0; i < sizeof v; ++i) o.b[at + i] = reinterpret_cast<const uint8_t*>(&v)[i]; });
    return o;
}
template <class M> M unpack(const uint8_t (&b)[kBodyMax]) {
    M m{};
    M::fields(m, [&]<class T>(T& v, uint32_t at) {
        if constexpr (sizeof(T) == 1) v = T(b[at]); // bool 也在這裡：不是 0 就是 true
        else for (uint32_t i = 0; i < sizeof v; ++i) reinterpret_cast<uint8_t*>(&v)[i] = b[at + i];
    });
    return m;
}
template <class M> M unpack(const Body& o) { return unpack<M>(o.b); }

// 同一份定義的表：給不認得型別的人用（面板印內容、框架看 key）
enum class FieldType : uint8_t { U8, U16, U32, U64, I32, I64, Bool };
struct EnumName { const char* name; uint8_t value; };                                // 最後一個的 name 是 nullptr
struct FieldDef { const char* name; FieldType type; uint8_t at; const EnumName* names; }; // names：enum 才有
struct MessageDef { const char* event; const FieldDef* field; uint8_t count; int8_t key; }; // key：第幾個欄位（0 起）；-1 = 沒有
inline uint64_t field_value(const FieldDef& f, const uint8_t (&b)[kBodyMax]) { // I32、I64 是補好正負號的
    static constexpr uint8_t bytes[] = {1, 2, 4, 8, 4, 8, 1};
    uint64_t v = 0;
    for (uint32_t i = 0; i < bytes[uint8_t(f.type)]; ++i) v |= uint64_t(b[f.at + i]) << (8 * i);
    return f.type == FieldType::I32 ? uint64_t(int64_t(int32_t(v))) : f.type == FieldType::Bool ? v != 0 : v;
}
template <size_t N> const MessageDef* find_message(const MessageDef (&all)[N], const char* event) {
    for (const auto& m : all) {
        const char *a = m.event, *e = event;
        while (*a && *a == *e) ++a, ++e;
        if (*a == *e) return &m;
    }
    return nullptr;
}
// "disk=1, times=3"、"service=7, kind=PAGE"。回傳幾個字；放不下就停在放得下的地方
inline uint32_t format(const MessageDef& m, const uint8_t (&b)[kBodyMax], char* out, uint32_t cap) {
    uint32_t n = 0;
    auto add = [&](const char* s) { for (; *s && n + 1 < cap; ++s) out[n++] = *s; };
    for (uint32_t i = 0; i < m.count; ++i) {
        uint64_t v = field_value(m.field[i], b);
        const bool negative = (m.field[i].type == FieldType::I32 || m.field[i].type == FieldType::I64) && int64_t(v) < 0;
        char t[24];
        uint32_t k = sizeof t - 1;
        t[k] = 0;
        if (negative) v = 0 - v;
        do t[--k] = char('0' + v % 10); while (v /= 10);
        if (negative) t[--k] = '-';
        if (i) add(", ");
        add(m.field[i].name);
        add("=");
        const char* word = t + k;
        for (const EnumName* e = m.field[i].names; e && e->name; ++e) if (e->value == field_value(m.field[i], b)) word = e->name; // 不認得的印數字
        add(word);
    }
    if (cap) out[n] = 0;
    return n;
}
} // namespace zeton::svc
