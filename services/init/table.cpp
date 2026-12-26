// Zeton z-init — 服務清單（services.xml）和服務表
//
// 清單每隻 z-init 自己從開機檔讀；表放在兩隻共享的一頁，備的接手時不直接相信它：
// 每一筆有檢查碼；要動手之前先寫「準備」和第幾次，做完才寫「完成」。
#include "init.h"

namespace zeton::zi {

Service g_services[kMaxServices];
int g_count = 0;

namespace {
extern "C" const char zi_services_begin[], zi_services_end[];
asm(".section .rodata.services, \"a\"\n .global zi_services_begin\nzi_services_begin:\n .incbin \"" ZI_SERVICES_XML "\"\n .global zi_services_end\nzi_services_end:\n .byte 0\n .previous\n");

constexpr uint32_t kEntryMagic = 0x5952544E; // "NTRY"
alignas(16) uint8_t g_heap[96 << 10];

int g_left_out = 0; // 清單上有、但放不下的
int find(const char* name) {
    for (int i = 0; i < g_count; ++i) if (g_services[i].name[0] && eq(g_services[i].name, name)) return i;
    return -1;
}
using Element = scxml::XmlElement;
bool is(const Element* e, const char* tag) { return eq(scxml::api().xml_local(e->tag), tag); }
Service blank() { // 空位：不啟動、沒有人找得到
    Service s{};
    s.on_invoke = true;
    s.terminal = s.dma_index = -1;
    return s;
}
bool head(const Element* e, Service& s, const char** why) { // name、priority、start
    const auto& a = scxml::api();
    s = blank();
    s.on_invoke = false;
    const char *name = a.xml_attr(e, "name"), *prio = a.xml_attr(e, "priority"), *start = a.xml_attr(e, "start");
    *why = "a service needs a z- name shorter than 32 and a priority from 1 to 60";
    size_t n = 0;
    for (; name && name[n] && n < 31; ++n) s.name[n] = name[n];
    if (n < 3 || name[n] || name[0] != 'z' || name[1] != '-' || eq(name, "z-init")) return false;
    unsigned p = 0;
    for (; prio && *prio >= '0' && *prio <= '9' && p < 100; ++prio) p = p * 10 + unsigned(*prio - '0');
    if (!p || p > 60) return false; // 61 以上留給 z-init
    s.priority = uint8_t(p);
    *why = "the name is in use";
    if (find(name) >= 0) return false;
    *why = "start is \"boot\" or \"invoke\"";
    s.on_invoke = start && eq(start, "invoke");
    return !start || s.on_invoke || eq(start, "boot");
}
bool need(const Element* c, int id, const char** why) {
    static const struct { const char* name; uint16_t bit; } known[] = {{"console", kNeedConsole}, {"trace", kNeedTrace}, {"klog", kNeedKlog}, {"debug", kNeedDebug}, {"screen", kNeedScreen}, {"scene", kNeedScene}, {"devices", kNeedDevices}, {"pane", kNeedPane}, {"ps2", kNeedPs2}, {"states", kNeedStates}};
    Service& s = g_services[id];
    for (const auto* at = c->attrs; at; at = at->next) {
        *why = "<need device=… dma=…> is one device like \"virtio:2\" and 4K to 1M";
        if (eq(at->name, "device")) {
            size_t n = 0;
            for (; at->value[n] && n < sizeof s.device - 1; ++n) s.device[n] = at->value[n];
            if (!n || at->value[n]) return false;
            continue;
        }
        if (eq(at->name, "dma")) {
            uint32_t v = 0;
            const char* p = at->value;
            for (; *p >= '0' && *p <= '9' && v < 10000; ++p) v = v * 10 + uint32_t(*p - '0');
            if ((*p != 'K' && *p != 'M') || p[1]) return false;
            v = *p == 'M' ? v * 256 : v / 4;
            if (!v || v > kDmaPages || v & (v - 1)) return false;
            s.dma = uint16_t(v);
            continue;
        }
        *why = "<need> knows console, trace, klog, debug, screen, devices, pane, ps2 and states, for one service each, and scene";
        uint16_t bit = 0;
        for (const auto& k : known) if (eq(at->name, k.name)) bit = k.bit;
        for (int i = 0; i < g_count && bit != kNeedScene; ++i) if (g_services[i].need & bit) return false;
        if (!bit || !eq(at->value, "1")) return false;
        s.need |= bit;
    }
    return true;
}
// 裡面寫的權限。out：提到的這一支是不是清單太長而放不下的（當作沒寫）
template <class F> bool body(const Element* e, int id, F&& out, const char** why) {
    const auto& a = scxml::api();
    for (auto* c = e->first_child; c; c = c->next_sibling) {
        if (is(c, "need")) { if (!need(c, id, why)) return false; continue; }
        if (is(c, "manage")) {
            *why = "<manage user=…> is \"admin\" or \"guest\"";
            const char* u = a.xml_attr(c, "user");
            g_services[id].user = u && eq(u, "admin") ? kAdmin : u && eq(u, "guest") ? kGuest : kNobody;
            if (!g_services[id].user) return false;
            continue;
        }
        const char* to = a.xml_attr(c, "to");
        const int t = to ? find(to) : -1;
        if (to && out(to)) continue;
        if (is(c, "call")) {
            *why = "<call to=…> must name another service";
            if (t < 0 || t == id) return false;
            g_services[id].may_call |= bit(t);
        } else if (is(c, "send")) {
            *why = "<send to=…> must name another service";
            if (t < 0 || t == id) return false;
            g_services[id].may_send |= bit(t);
            if (const char* as = a.xml_attr(c, "as")) {
                *why = "<send as=…> knows \"terminal\", once for one service";
                if (!eq(as, "terminal") || g_services[id].terminal >= 0) return false;
                g_services[id].terminal = int8_t(t);
            }
        } else if (is(c, "invoke")) {
            *why = "<invoke to=…> must name a service with start=\"invoke\"";
            if (t < 0 || !g_services[t].on_invoke) return false;
            g_services[id].may_invoke |= bit(t);
        } else { // 看不懂就說，不要當作沒寫
            *why = "only <need>, <invoke>, <send>, <call> and <manage> are supported inside <service>";
            return false;
        }
    }
    const char* after = a.xml_attr(e, "after"); // 空白分隔
    *why = "after=… must name services that start at boot";
    while (after && *after) {
        char one[32];
        size_t n = 0;
        while (*after == ' ') ++after;
        for (; *after && *after != ' ' && n < 31; ++after) one[n++] = *after;
        one[n] = 0;
        if (!n) break;
        if (out(one)) continue;
        const int t = find(one);
        if (t < 0 || g_services[t].on_invoke) return false;
        g_services[id].after |= bit(t);
    }
    return true;
}
template <class F> bool circle(F&& to) { // 每一輪拿掉不指向別人的，拿不完就是有圈
    for (uint64_t left = g_count == 64 ? ~0ull : (1ull << g_count) - 1; left;) {
        uint64_t next = left;
        for (int i = 0; i < g_count; ++i) if (!(to(g_services[i]) & left)) next &= ~bit(i);
        if (next == left) return true;
        left = next;
    }
    return false;
}
bool links_ok(const char** why) { // 整份清單合起來
    *why = "after=… goes in a circle";
    if (circle([](const Service& s) { return s.after; })) return false;
    *why = "too many <send> (128 in all, 8 partners for one service)";
    int channels = 0;
    for (int i = 0; i < g_count; ++i) {
        uint32_t peers = 0;
        for (int k = 0; k < g_count; ++k) {
            channels += g_services[i].may_send >> k & 1;
            peers += (g_services[i].may_send >> k | g_services[k].may_send >> i) & 1;
        }
        if (peers > svc::kMaxPeers) return false;
    }
    if (channels > int(kMaxChannels)) return false;
    *why = "too many <call> (16 in all, 4 for one service, 8 callers of one service)";
    int pairs = 0;
    for (int i = 0; i < g_count; ++i) {
        uint32_t out = 0, in = 0;
        for (int k = 0; k < g_count; ++k) { out += g_services[i].may_call >> k & 1; in += g_services[k].may_call >> i & 1; }
        if (out > svc::kMaxCalls || in > svc::kMaxClients) return false;
        pairs += int(out);
    }
    if (pairs > int(kMaxCallPairs)) return false;
    *why = "<call> goes in a circle"; // 只能由上往下：不然互相等，誰都動不了
    return !circle([](const Service& s) { return s.may_call; });
}
bool driver_index(int id, uint32_t taken, const char** why) { // taken：這幾塊 DMA 記憶體不能用
    Service& s = g_services[id];
    if (!s.dma && !s.device[0]) return true;
    *why = "at most 5 drivers, and <need device> goes with dma";
    if (!s.dma || !s.device[0] || s.need & kNeedPane) return false; // pane 的頁和驅動的暫存器放在同一段格子
    for (int i = 0; i < g_count; ++i) if (g_services[i].dma_index >= 0) taken |= 1u << g_services[i].dma_index;
    for (uint32_t k = 0; k < kMaxDma; ++k) if (!(taken >> k & 1)) { s.dma_index = int8_t(k); return true; }
    return false;
}
bool parse(const char* text, size_t len, const char** why) {
    const auto& a = scxml::api();
    scxml::Arena arena{g_heap, sizeof g_heap, 0};
    Element* root = a.parse_xml(text, len, &arena, why);
    if (!root) return false;
    *why = "the root element is not <services version=\"1\">";
    const char* v = a.xml_attr(root, "version");
    if (!is(root, "services") || !v || !eq(v, "1")) return false;
    g_count = g_left_out = 0;
    for (auto* e = root->first_child; e; e = e->next_sibling) {
        if (!is(e, "service")) continue;
        if (g_count == kMaxServices) { ++g_left_out; continue; } // 滿了：後面的不要，前面的照常
        if (!head(e, g_services[g_count], why)) return false;
        ++g_count;
    }
    auto left_out = [&](const char* name) { for (auto* e = root->first_child; g_left_out && e; e = e->next_sibling) if (const char* n = a.xml_attr(e, "name"); n && eq(n, name) && find(n) < 0) return true; return false; };
    int id = 0;
    for (auto* e = root->first_child; e && id < g_count; e = e->next_sibling)
        if (is(e, "service") && !body(e, id++, left_out, why)) return false;
    if (!links_ok(why)) return false;
    for (id = 0; id < g_count; ++id) if (!driver_index(id, 0, why)) return false;
    return true;
}
uint32_t crc(const Entry& e) {
    uint32_t c = ~0u;
    auto* p = reinterpret_cast<const uint8_t*>(&e);
    for (size_t i = 0; i < offsetof(Entry, check); ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}
} // namespace

void service_boot_files(int id) {
    Service& s = g_services[id];
    s.elf = find_file("services/", s.name, ".elf");
    s.statemap = find_file("services/", s.name, ".statemap");
}
void read_services() {
    const char* why = nullptr;
    const FileInfo* f = find_file("services.xml");
    if (!f || !parse(reinterpret_cast<const char*>(file_data(f)), f->size, &why)) {
        if (f && !g_have_told) Line().s("[z-init] services.xml: ").s(why).s("; using the built-in list").end();
        if (!parse(zi_services_begin, size_t(zi_services_end - zi_services_begin), &why)) g_count = 0;
    }
    if (g_left_out && !g_have_told) Line().s("[z-init] services.xml: full, only ").d(uint64_t(kMaxServices)).s(" services fit; the last ").d(uint64_t(g_left_out)).s(" are left out").end();
    for (int i = 0; i < g_count; ++i) {
        Service& s = g_services[i];
        service_boot_files(i);
        s.chart = find_file("services/", s.name, ".scxml");
    }
}

// ---- 執行中加入的（add.cpp） ----
void service_withdraw(int id) { // 恢復成沒有這支；它是最後一格也照樣留著空位
    for (int i = 0; i < g_count; ++i) {
        Service& s = g_services[i];
        s.may_send &= ~bit(id);
        s.may_call &= ~bit(id);
        s.may_invoke &= ~bit(id);
        s.after &= ~bit(id);
    }
    g_services[id] = blank();
}
void service_grant(int id, const Grants& g) { // 現有的服務可以找它
    for (int i = 0; i < g_count; ++i) {
        Service& s = g_services[i];
        if (g.send >> i & 1) s.may_send |= bit(id);
        if (g.call >> i & 1) s.may_call |= bit(id);
        if (g.invoke >> i & 1) s.may_invoke |= bit(id);
    }
}
int free_service() { // 空的一格；-1 = 滿了
    for (int i = 0; i < g_count; ++i) if (!g_services[i].name[0]) return i;
    if (g_count == kMaxServices) return -1;
    g_services[g_count] = blank();
    return g_count++;
}
// 新服務帶的那一筆 <service>：寫法同 services.xml，另外 <from service="z-demo" send="1" call="1" invoke="1"/> 是要現有的服務能找它。
// 放進 g_services[id]，檢查和清單合起來對不對。不管結果，呼叫的人之後要 service_withdraw
bool read_added(const char* text, size_t len, int id, uint32_t taken, Grants& g, const char** why) {
    const auto& a = scxml::api();
    scxml::Arena arena{g_heap, sizeof g_heap, 0};
    g = Grants{};
    Element* e = a.parse_xml(text, len, &arena, why);
    if (!e) return false;
    *why = "the manifest is not one <service>";
    if (!is(e, "service")) return false;
    Service s;
    if (!head(e, s, why)) return false;
    g_services[id] = s;
    Element* rest = nullptr; // <from> 先拿出來：body 不認得它
    for (Element *c = e->first_child, *last = nullptr; c; c = c->next_sibling) {
        if (!is(c, "from")) { (last ? last->next_sibling : rest) = c; last = c; continue; }
        *why = "<from service=…> must name another service, with send, call or invoke";
        const char* name = a.xml_attr(c, "service");
        const int from = name ? find(name) : -1;
        if (from < 0 || from == id) return false;
        for (const auto* at = c->attrs; at; at = at->next) {
            if (eq(at->name, "service")) continue;
            uint64_t* what = eq(at->name, "send") ? &g.send : eq(at->name, "call") ? &g.call : eq(at->name, "invoke") ? &g.invoke : nullptr;
            if (!what || !eq(at->value, "1")) return false;
            *what |= bit(from);
        }
        if (last) last->next_sibling = c->next_sibling;
    }
    e->first_child = rest;
    if (!body(e, id, [](const char*) { return false; }, why)) return false;
    *why = "<from invoke> needs start=\"invoke\"";
    if (g.invoke && !g_services[id].on_invoke) return false;
    service_grant(id, g);
    if (!links_ok(why) || !driver_index(id, taken, why)) return false;
    *why = "an added service cannot have that"; // 只能有一支的東西、管理者、終端機：只有開機清單能給；不能比負責除錯的那支優先
    const Service& n = g_services[id];
    if (n.need & ~kNeedScene || n.user == kAdmin || n.terminal >= 0) return false;
    *why = "its priority is too high";
    return n.priority < 60;
}

bool g_have_told = false;
Table& table() { return *reinterpret_cast<Table*>(kTableVa); }
void seal(Entry& e) { e.magic = kEntryMagic; e.check = crc(e); }
bool sound(const Entry& e) {
    return e.magic == kEntryMagic && e.check == crc(e) && e.state <= State::Refused && e.phase <= Phase::Stop && e.owner <= g_count && e.handle < 8;
}
void begin(int id, Phase p) {
    Entry& e = table().e[id];
    if (e.phase == Phase::None && e.tries < 255) ++e.tries; // 收回接著啟動，算同一次
    e.phase = p;
    seal(e);
    svc::fence();
}
void finish(int id, State s) {
    Entry& e = table().e[id];
    e.state = s;
    e.phase = Phase::None;
    e.tries = 0;
    svc::fence();
    seal(e);
}
void table_reset() {
    for (Entry& e : table().e) { e = Entry{}; seal(e); }
}

} // namespace zeton::zi
