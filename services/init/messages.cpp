// Zeton z-init — 每支服務自己會送的 event（ELF 的 .zeton.messages，zeton/message_table.h）：加入、換版時檢查，啟動時抄一份給面板和 z-shell 看
// 只有開發版：出貨版不能加入、換版，執行檔裡也沒有這一段
#include "init.h"
#include <zeton/message_table.h>
#include <zeton/messages.h>

namespace zeton::zi {
#ifndef ZETON_RELEASE
static_assert(kMessagesPages * kPage == kMaxServices * svc::kMessagesRoom);
static uint8_t* table_of(int id) { return reinterpret_cast<uint8_t*>(kMessagesVa) + uint32_t(id) * svc::kMessagesRoom; }

bool messages_map() {
    for (uint32_t i = 0; i < kMessagesPages; ++i) if (!map_copy(g_own, 0, kMessages + i, kMessagesVa + i * kPage, R | W)) return false;
    return true;
}
const char* messages_unfit(Elf e) { // nullptr = 可以。沒有這一段也收：只是印不出它送的內容
    uint64_t size = 0;
    const void* data = elf_section(e, ".zeton.messages", &size);
    if (!data) return nullptr;
    static svc::MessageInfo a, b;
    static char why[160];
    svc::MessageTable t(data, size);
    while (t.next(a)) {
        const auto* known = svc::find_message(msg::kDefs, a.def.event);
        bool fits = !known || svc::compatible(a.def, *known);
        for (int i = 0; i < g_count && fits; ++i) if (svc::find_message(table_of(i), a.def.event, b)) fits = svc::compatible(a.def, b.def); // 包括它自己現在這一版
        if (fits) continue;
        uint32_t n = 0;
        const char* const parts[] = {"它改了 event「", a.def.event, "」原本就有的欄位，和現在在跑的服務合不起來"};
        for (const char* p : parts) while (*p && n < sizeof why - 1) why[n++] = *p++;
        why[n] = 0;
        return why;
    }
    return t.good() && t.bytes() == size ? nullptr : "它帶的 event 定義壞掉了";
}
void messages_publish(int id) { // 這支服務要啟動了：換成它現在這一版的
    uint8_t* to = table_of(id);
    to[0] = 0; // 先說沒有，抄完才寫第一個字
    svc::fence();
    const FileInfo* f = g_services[id].elf;
    uint64_t size = 0;
    auto* from = f ? static_cast<const uint8_t*>(elf_section({file_data(f), f->size}, ".zeton.messages", &size)) : nullptr;
    if (!from || size < 8 || size > svc::kMessagesRoom) return;
    for (uint32_t i = 1; i < size; ++i) to[i] = from[i];
    svc::fence();
    to[0] = from[0];
}
void messages_forget(int id) { memset(table_of(id), 0, svc::kMessagesRoom); }
const svc::MessageDef* message_of(uint32_t from, const char* event) {
    static svc::MessageInfo m;
    return svc::find_message(msg::kDefs, table_of(0), uint32_t(g_count), from, event, m);
}
#else
const svc::MessageDef* message_of(uint32_t, const char* event) { return svc::find_message(msg::kDefs, event); }
#endif
} // namespace zeton::zi
