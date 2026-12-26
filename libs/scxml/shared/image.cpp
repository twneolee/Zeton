// Zeton libs/scxml — 共用映像開頭的表（說明見 zeton/scxml/api.h）
#include <zeton/scxml/api.h>

// 編譯器可能自己產生這兩個呼叫
extern "C" void* memset(void* d, int c, size_t n) { auto* p = static_cast<volatile uint8_t*>(d); while (n--) *p++ = uint8_t(c); return d; }
extern "C" void* memcpy(void* d, const void* s, size_t n) {
    auto* a = static_cast<volatile uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    while (n--) *a++ = *b++;
    return d;
}

namespace zeton::scxml {
[[gnu::section(".scxml_api"), gnu::used, gnu::visibility("default")]] extern constinit const Api kApi = {
    kApiMagic, kApiVersion, (sizeof(Api) - 16) / 8,
    [](Arena* a) { return Chart::create(*a); },
    [](Chart* c, const char* t, size_t n, Arena* a, int id, const Hooks* h, const char** e) { return c->load(t, n, *a, id, *h, e); },
    [](Chart* c) { c->start(); },
    [](Chart* c, const char* ev) { c->post(ev); },
    [](Chart* c) { c->process(); },
    [](const Chart* c, const char* s) { return c->is(s); },
    [](const Chart* c) { return c->running(); },
    [](const Chart* c) { return c->name(); },
    [](const Chart* c) { return c->state_count(); },
    [](const Chart* c, int i) { return c->state_id(i); },
    [](const Chart* c) { return c->configuration(); },
    [](const Chart* c, int i) { return c->is_atomic(i); },
    [](const char* s, size_t n, Arena* a, const char** e) { return parse_xml(s, n, *a, e); },
    [](const XmlElement* e, const char* n) { return scxml::xml_attr(e, n); },
    [](const char* t) { return scxml::xml_local(t); },
    [](Chart* c, const char* ev) { c->raise(ev); },
    [](Chart* c) { c->cancel(); },
    [](const Chart* c, int i) { return c->parent(i); },
};
} // namespace zeton::scxml
