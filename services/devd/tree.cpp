// z-devd — 韌體的表：ACPI 的 MCFG、DTB 的 virtio,mmio 和 pci-host-ecam-generic（階段二 §8.2）
#include "devd.h"

// ---- ACPI：只要 MCFG，不寫 AML 直譯器 ----
static bool summed(uint64_t p, uint32_t len) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; ++i) sum = uint8_t(sum + phys::u8(p + i));
    return !sum;
}
bool read_acpi(uint64_t rsdp, Host& host) {
    if (!rsdp || phys::u64(rsdp) != 0x2052545020445352ull || !summed(rsdp, 20)) return false; // "RSD PTR "
    const bool wide = phys::u8(rsdp + 15) >= 2 && phys::u64(rsdp + 24);
    const uint64_t root = wide ? phys::u64(rsdp + 24) : phys::u32(rsdp + 16);
    const uint32_t len = phys::u32(root + 4), each = wide ? 8 : 4;
    if (len < 36 || len > 4096 || !summed(root, len)) return false;
    for (uint32_t o = 36; o + each <= len; o += each) {
        const uint64_t t = wide ? phys::u64(root + o) : phys::u32(root + o);
        if (phys::u32(t) != 0x4746434D) continue; // "MCFG"
        const uint32_t n = phys::u32(t + 4);
        if (n < 60 || n > 4096 || !summed(t, n)) return false;
        const uint64_t base = phys::u64(t + 44); // 第一筆就好：第 0 段
        if (phys::u8(t + 52) || phys::u8(t + 53) || base & 0xFFFFF) return true;
        host.first = phys::u8(t + 54);
        host.last = phys::u8(t + 55);
        host.ecam = host.last >= host.first ? base : 0;
        host.coherent = 1;
        return true;
    }
    return true; // 沒有 MCFG：用 0xCF8
}

// ---- DTB ----
namespace {
alignas(8) uint8_t g_struct[96 << 10], g_strings[16 << 10];
uint32_t g_struct_len, g_strings_len;
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

struct Prop {
    const uint8_t* p = nullptr;
    uint32_t len = 0;
    uint32_t cell(uint32_t i) const { return (i + 1) * 4 <= len ? be32(p + i * 4) : 0; }
    uint32_t cells() const { return len / 4; }
    uint64_t number(uint32_t i, uint32_t n) const { uint64_t v = 0; while (n--) v = v << 32 | cell(i++); return v; }
    bool has(const char* want) const { // 字串清單（compatible）
        for (uint32_t i = 0; i < len;) {
            uint32_t k = 0;
            bool same = true;
            for (; i + k < len && p[i + k]; ++k) if (same && uint8_t(want[k]) != p[i + k]) same = false; // want 先結束：'\0' 不會等於
            if (same && !want[k]) return true;
            i += k + 1;
        }
        return false;
    }
};
constexpr int kMaxDepth = 16;
struct Node { Prop compatible, reg, interrupts, map, map_mask, status, bus_range; uint32_t acells = 2, scells = 1, icells = 0, phandle = 0; bool coherent = false; };
Node g_node[kMaxDepth];
struct Controller { uint32_t phandle, acells, icells; bool gic; }; // 中斷控制器：interrupt-map 每一筆多長要看它
Controller g_controller[8];
uint32_t g_controllers;
bool g_coherent; // 沒寫的時候：RISC-V 是一致的，ARM 不是

template <class F> bool walk(F&& on_end) { // on_end(深度)：節點的屬性都讀到了
    int depth = -1;
    uint32_t o = 0;
    while (o + 4 <= g_struct_len) {
        const uint32_t tok = be32(g_struct + o);
        o += 4;
        if (tok == 1) {
            if (++depth >= kMaxDepth) return false;
            while (o < g_struct_len && g_struct[o]) ++o;
            o = (o + 4) & ~3u;
            g_node[depth] = Node{};
        } else if (tok == 2) {
            if (depth < 0) return false;
            on_end(depth--);
        } else if (tok == 3) {
            if (depth < 0 || o + 8 > g_struct_len) return false;
            const uint32_t len = be32(g_struct + o), at = be32(g_struct + o + 4);
            o += 8;
            if (len > g_struct_len - o || at >= g_strings_len) return false;
            const Prop v{g_struct + o, len};
            o = (o + len + 3) & ~3u;
            const char* n = reinterpret_cast<const char*>(g_strings + at); // 最後一個 byte 一定是 0（read_dtb）
            Node& c = g_node[depth];
            const struct { const char* name; Prop* to; } keep[] = {{"compatible", &c.compatible}, {"reg", &c.reg}, {"interrupts", &c.interrupts}, {"interrupt-map", &c.map}, {"interrupt-map-mask", &c.map_mask}, {"status", &c.status}, {"bus-range", &c.bus_range}};
            for (const auto& k : keep) if (zt::same(n, k.name)) *k.to = v;
            const struct { const char* name; uint32_t* to; } numbers[] = {{"#address-cells", &c.acells}, {"#size-cells", &c.scells}, {"#interrupt-cells", &c.icells}, {"phandle", &c.phandle}};
            for (const auto& k : numbers) if (zt::same(n, k.name)) *k.to = v.cell(0);
            if (zt::same(n, "dma-coherent")) c.coherent = true;
        } else if (tok == 9) return depth == -1;
        else if (tok != 4) return false;
    }
    return false;
}
// GIC：<種類 號碼 觸發>，種類 0 = SPI（+ 32）。PLIC：<號碼>
bool line(const Controller& c, const Prop& v, uint32_t at, uint32_t& irq) {
    if (at + c.icells > v.cells()) return false;
    if (!c.gic) { irq = v.cell(at); return irq; }
    irq = v.cell(at + 1) + 32;
    return v.cell(at) == 0;
}
const Controller* controller(uint32_t phandle) {
    for (uint32_t i = 0; i < g_controllers; ++i) if (g_controller[i].phandle == phandle) return &g_controller[i];
    return nullptr;
}
bool okay(const Node& n) { return !n.status.len || n.status.has("okay") || n.status.has("ok"); }

void virtio_mmio(const Node& n, const Node& up) {
    if (up.acells > 2 || up.scells > 2 || n.reg.cells() < up.acells + up.scells) return;
    const uint64_t base = n.reg.number(0, up.acells), size = n.reg.number(up.acells, up.scells);
    if (base & 3 || size < 0x100 || size > 0x10000) return;
    volatile uint8_t* p = phys::at(base);
    if (!p) return;
    auto reg = [&](uint32_t o) { return *reinterpret_cast<volatile uint32_t*>(p + o); };
    const uint32_t version = reg(4), id = reg(8);
    if (reg(0) != 0x74726976 || !id || (version != 1 && version != 2)) return; // 空的插槽 id = 0
    if (known(svc::Bus::Mmio, base, (reg(12) & 0xFFFF) | id << 16)) return;
    svc::Device* d = g_found.add();
    if (!d) return;
    name(*d, "virtio:", id);
    d->bus = svc::Bus::Mmio;
    d->where = base;
    d->vendor = uint16_t(reg(12));
    d->device = uint16_t(id);
    d->legacy = version == 1;
    d->coherent = g_coherent || n.coherent || up.coherent;
    d->region[0] = {base, uint32_t(size), 0, {}};
    if (g_controllers) d->irq_known = line(g_controller[0], n.interrupts, 0, d->irq); // 沒寫 interrupt-parent 的，用第一個
    d->stop[d->stops++] = {base + 0x70, svc::Space::Memory, 4, 0, 0, 0xFFFFFFFF, 0}; // status 寫 0，讀到 0 才算停好
}
void pci_host(const Node& n, const Node& up, Host& h) {
    if (up.acells > 2 || up.scells > 2 || n.reg.cells() < up.acells + up.scells) return;
    h.ecam = n.reg.number(0, up.acells);
    const uint64_t buses = n.reg.number(up.acells, up.scells) >> 20;
    h.first = n.bus_range.len >= 8 ? uint8_t(n.bus_range.cell(0)) : 0;
    h.last = n.bus_range.len >= 8 ? uint8_t(n.bus_range.cell(1)) : 255;
    if (buses && h.first + buses - 1 < h.last) h.last = uint8_t(h.first + buses - 1);
    h.coherent = g_coherent || n.coherent;
    h.mask = n.map_mask.cell(0) & 0xF800;
    for (uint32_t i = 0; i + 5 <= n.map.cells() && h.ways < 128;) { // 子位址 3 格、pin、控制器、它的位址、它的中斷
        const Controller* c = controller(n.map.cell(i + 4));
        if (!c || !c->icells) break;
        Host::Way& w = h.way[h.ways];
        w = {n.map.cell(i) & 0xF800, n.map.cell(i + 3), 0};
        if (line(*c, n.map, i + 5 + c->acells, w.irq)) ++h.ways;
        i += 5 + c->acells + c->icells;
    }
}
} // namespace

bool read_dtb(uint64_t dtb, uint32_t arch, Host& host, bool& has_host) {
    if (!dtb || dtb & 7) return false;
    auto head = [&](uint32_t i) { return __builtin_bswap32(phys::u32(dtb + i * 4)); };
    if (head(0) != 0xD00DFEED) return false;
    const uint32_t total = head(1), st = head(2), str = head(3);
    g_strings_len = head(8);
    g_struct_len = head(9);
    if (total > 4u << 20 || g_struct_len > sizeof g_struct || g_strings_len >= sizeof g_strings || !g_strings_len || st > total || g_struct_len > total - st || str > total || g_strings_len > total - str) return false;
    for (uint32_t i = 0; i < g_struct_len; ++i) g_struct[i] = phys::u8(dtb + st + i);
    for (uint32_t i = 0; i < g_strings_len; ++i) g_strings[i] = phys::u8(dtb + str + i);
    g_strings[g_strings_len++] = 0;
    g_controllers = 0;
    g_coherent = arch == 2;
    const bool good = walk([](int d) { // 先找中斷控制器：可能寫在後面
        const Node& n = g_node[d];
        const bool gic = n.compatible.has("arm,cortex-a15-gic") || n.compatible.has("arm,gic-v3") || n.compatible.has("arm,gic-400"), plic = n.compatible.has("riscv,plic0") || n.compatible.has("sifive,plic-1.0.0");
        if ((gic || plic) && g_controllers < 8 && n.icells && n.icells <= 4 && n.acells <= 2) g_controller[g_controllers++] = {n.phandle, n.acells, n.icells, gic};
    });
    if (!good) return false;
    return walk([&](int d) {
        const Node& n = g_node[d];
        if (!d || !okay(n)) return;
        if (n.compatible.has("virtio,mmio")) virtio_mmio(n, g_node[d - 1]);
        if (!has_host && n.compatible.has("pci-host-ecam-generic")) { pci_host(n, g_node[d - 1], host); has_host = host.ecam; }
    });
}
