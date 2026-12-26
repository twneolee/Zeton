// Zeton — .zeton.messages：一支服務自己會送的 event 長什麼樣子（階段二 §4.2，只有開發版）
//
// 由 tools/messages 產生，跟著執行檔走：執行中加入、換版的服務，面板和 z-shell 不用重新 build 也印得出它送的內容。只給人看，服務之間收送照舊用編好的 struct。
// 是別人給的檔案，所以不可信：讀的時候每一步都先看會不會超出去，字串都有結尾。
//
// 格式（都是一個一個 byte，沒有對齊）："ZMSG"、版本 1、幾個 event、總長度（u16，小的在前）；接著每個 event：
//   名稱\0、第幾個欄位是 key（0 起，255 = 沒有）、幾個欄位；每個欄位：型別（FieldType）、位置、幾個 enum 值、名稱\0；每個 enum 值：值、名稱\0
#pragma once
#include <zeton/message.h>

namespace zeton::svc {
constexpr uint32_t kMessagesRoom = 2048;  // 一支服務最多這麼長
constexpr uint8_t kMessagesVersion = 1;

struct MessageInfo { // 讀出來的一個：名稱直接指到那張表裡
    MessageDef def;
    FieldDef field[kBodyMax];
    EnumName name[128];
};
class MessageTable {
    const uint8_t* p = nullptr;
    uint32_t size = 0, at = 0;
    uint8_t left = 0;
    bool bad = false;

    int byte() { if (at < size) return p[at++]; bad = true; return 0; }
    const char* text(uint32_t most) { // 名稱：小寫、數字、_、. ；enum 的可以大寫
        const uint32_t from = at;
        while (at < size && p[at] && at - from <= most) {
            const uint8_t c = p[at];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.')) { bad = true; return ""; }
            ++at;
        }
        if (at >= size || p[at] || at == from || at - from > most) { bad = true; return ""; }
        ++at;
        return reinterpret_cast<const char*>(p + from);
    }

  public:
    MessageTable(const void* data, uint64_t room) { // room：最多可以讀到哪裡
        p = static_cast<const uint8_t*>(data);
        if (!p || room < 8 || p[0] != 'Z' || p[1] != 'M' || p[2] != 'S' || p[3] != 'G' || p[4] != kMessagesVersion) { bad = true; return; }
        left = p[5];
        size = uint32_t(p[6]) | uint32_t(p[7]) << 8;
        at = 8;
        if (size < 8 || size > room || size > kMessagesRoom) bad = true;
    }
    uint32_t bytes() const { return size; }
    bool good() const { return !bad; }              // 讀完以後看：false = 這張表壞了
    bool next(MessageInfo& m) {                     // false = 沒有了，或壞了
        if (bad) return false;
        if (!left) { bad = at != size; return false; }
        --left;
        m.def.event = text(55);
        const int key = byte(), count = byte();
        if (!count || count > int(kBodyMax) || (key != 255 && key >= count)) bad = true;
        uint32_t end = 0, names = 0;
        for (int i = 0; i < count && !bad; ++i) {
            static constexpr uint8_t bytes[] = {1, 2, 4, 8, 4, 8, 1};
            const int type = byte(), where = byte(), values = byte();
            FieldDef& f = m.field[i];
            f.name = text(31);
            if (bad || type > int(FieldType::Bool) || uint32_t(where) < end || uint32_t(where) + bytes[type] > kBodyMax || names + uint32_t(values) + 1 > sizeof m.name / sizeof *m.name) { bad = true; break; }
            end = uint32_t(where) + bytes[type];    // 照順序，不能疊在一起
            f.type = FieldType(type);
            f.at = uint8_t(where);
            f.names = values ? m.name + names : nullptr;
            for (int k = 0; k < values && !bad; ++k) { m.name[names].value = uint8_t(byte()); m.name[names++].name = text(47); }
            if (values) m.name[names++] = {nullptr, 0};
        }
        m.def.field = m.field;
        m.def.count = uint8_t(count);
        m.def.key = key == 255 ? int8_t(-1) : int8_t(key);
        return !bad;
    }
};
inline bool find_message(const void* table, const char* event, MessageInfo& m) {
    for (MessageTable t(table, kMessagesRoom); t.next(m);) {
        const char *a = m.def.event, *e = event;
        while (*a && *a == *e) ++a, ++e;
        if (*a == *e) return true;
    }
    return false;
}
// 兩邊都認得的欄位要一樣，才能互送：型別、位置、key。名稱可以改，後面可以多
inline bool compatible(const MessageDef& a, const MessageDef& b) {
    const int n = a.count < b.count ? a.count : b.count;
    for (int i = 0; i < n; ++i) if (a.field[i].type != b.field[i].type || a.field[i].at != b.field[i].at || (a.key == i) != (b.key == i)) return false;
    return true;
}
// 送的是第幾支（0 = 不知道，例如 z-init 替人轉的）。以送的那支為準；不知道就先看自己認得的，再看有沒有哪一支會送。tables：每支 kMessagesRoom
template <size_t N> const MessageDef* find_message(const MessageDef (&known)[N], const uint8_t* tables, uint32_t services, uint32_t from, const char* event, MessageInfo& m) {
    if (from && from <= services && find_message(tables + (from - 1) * kMessagesRoom, event, m)) return &m.def;
    if (const auto* d = find_message(known, event)) return d;
    for (uint32_t i = 0; !from && i < services; ++i) if (find_message(tables + i * kMessagesRoom, event, m)) return &m.def;
    return nullptr;
}
} // namespace zeton::svc
