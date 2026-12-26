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

int find(const char* name) {
    for (int i = 0; i < g_count; ++i) if (eq(g_services[i].name, name)) return i;
    return -1;
}
bool parse(const char* text, size_t len, const char** why) {
    const auto& a = scxml::api();
    scxml::Arena arena{g_heap, sizeof g_heap, 0};
    scxml::XmlElement* root = a.parse_xml(text, len, &arena, why);
    if (!root) return false;
    *why = "the root element is not <services version=\"1\">";
    const char* v = a.xml_attr(root, "version");
    if (!eq(a.xml_local(root->tag), "services") || !v || !eq(v, "1")) return false;
    g_count = 0;
    for (auto* e = root->first_child; e; e = e->next_sibling) {
        if (!eq(a.xml_local(e->tag), "service")) continue;
        *why = "too many services (max 64)";
        if (g_count == kMaxServices) return false;
        Service& s = g_services[g_count];
        s = Service{};
        s.terminal = -1;
        const char *name = a.xml_attr(e, "name"), *prio = a.xml_attr(e, "priority"), *start = a.xml_attr(e, "start");
        *why = "a service needs a z- name shorter than 32 and a priority from 1 to 60";
        size_t n = 0;
        for (; name && name[n] && n < 31; ++n) s.name[n] = name[n];
        if (n < 3 || name[n] || name[0] != 'z' || name[1] != '-' || eq(name, "z-init") || find(name) >= 0) return false;
        unsigned p = 0;
        for (; prio && *prio >= '0' && *prio <= '9' && p < 100; ++prio) p = p * 10 + unsigned(*prio - '0');
        if (!p || p > 60) return false; // 61 以上留給 z-init
        s.priority = uint8_t(p);
        *why = "start is \"boot\" or \"invoke\"";
        s.on_invoke = start && eq(start, "invoke");
        if (start && !s.on_invoke && !eq(start, "boot")) return false;
        ++g_count;
    }
    int id = 0;
    for (auto* e = root->first_child; e; e = e->next_sibling) {
        if (!eq(a.xml_local(e->tag), "service")) continue;
        for (auto* c = e->first_child; c; c = c->next_sibling) {
            if (eq(a.xml_local(c->tag), "need")) {
                *why = "<need> knows console, trace, klog, debug, screen and devices, for one service each, and scene";
                static const struct { const char* name; uint8_t bit; } known[] = {{"console", kNeedConsole}, {"trace", kNeedTrace}, {"klog", kNeedKlog}, {"debug", kNeedDebug}, {"screen", kNeedScreen}, {"scene", kNeedScene}, {"devices", kNeedDevices}};
                for (const auto* at = c->attrs; at; at = at->next) {
                    uint8_t bit = 0;
                    for (const auto& k : known) if (eq(at->name, k.name)) bit = k.bit;
                    for (int i = 0; i < g_count && bit != kNeedScene; ++i) if (g_services[i].need & bit) return false;
                    if (!bit || !eq(at->value, "1")) return false;
                    g_services[id].need |= bit;
                }
                continue;
            }
            if (eq(a.xml_local(c->tag), "manage")) {
                *why = "<manage user=…> is \"admin\" or \"guest\"";
                const char* u = a.xml_attr(c, "user");
                g_services[id].user = u && eq(u, "admin") ? kAdmin : u && eq(u, "guest") ? kGuest : kNobody;
                if (!g_services[id].user) return false;
                continue;
            }
            const bool send = eq(a.xml_local(c->tag), "send");
            *why = "only <need>, <invoke>, <send> and <manage> are supported inside <service>"; // 看不懂就說，不要當作沒寫
            if (!send && !eq(a.xml_local(c->tag), "invoke")) return false;
            const char* to = a.xml_attr(c, "to");
            const int t = to ? find(to) : -1;
            if (send) {
                *why = "<send to=…> must name another service";
                if (t < 0 || t == id) return false;
                g_services[id].may_send |= bit(t);
                if (const char* as = a.xml_attr(c, "as")) {
                    *why = "<send as=…> knows \"terminal\", once for one service";
                    if (!eq(as, "terminal") || g_services[id].terminal >= 0) return false;
                    g_services[id].terminal = int8_t(t);
                }
                continue;
            }
            *why = "<invoke to=…> must name a service with start=\"invoke\"";
            if (t < 0 || !g_services[t].on_invoke) return false;
            g_services[id].may_invoke |= bit(t);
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
            const int t = find(one);
            if (t < 0 || g_services[t].on_invoke) return false;
            g_services[id].after |= bit(t);
        }
        ++id;
    }
    *why = "after=… goes in a circle"; // 每一輪拿掉不用等的，拿不完就是有圈
    for (uint64_t left = g_count == 64 ? ~0ull : (1ull << g_count) - 1; left;) {
        uint64_t next = left;
        for (int i = 0; i < g_count; ++i) if (!(g_services[i].after & left)) next &= ~bit(i);
        if (next == left) return false;
        left = next;
    }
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
    return channels <= int(kMaxChannels);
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

void read_services() {
    const char* why = nullptr;
    const FileInfo* f = find_file("services.xml");
    if (!f || !parse(reinterpret_cast<const char*>(file_data(f)), f->size, &why)) {
        if (f && !g_have_told) Line().s("[z-init] services.xml: ").s(why).s("; using the built-in list").end();
        if (!parse(zi_services_begin, size_t(zi_services_end - zi_services_begin), &why)) g_count = 0;
    }
    for (int i = 0; i < g_count; ++i) {
        Service& s = g_services[i];
        s.elf = find_file("services/", s.name, ".elf");
        s.statemap = find_file("services/", s.name, ".statemap");
        s.chart = find_file("services/", s.name, ".scxml");
    }
}

int channel(int from, int to) { // 照清單的順序編號，兩隻 z-init 算出來一樣
    if (!(g_services[from].may_send >> to & 1)) return -1;
    int n = 0;
    for (int i = 0; i <= from; ++i)
        for (int k = 0; k < (i == from ? to : g_count); ++k) n += g_services[i].may_send >> k & 1;
    return n;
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
