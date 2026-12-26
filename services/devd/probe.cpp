// z-devd — PCI：看每個插槽有什麼（階段二 §8.2、§8.3）。看得懂的只有 virtio，其他的記下編號和類別
#include "devd.h"

namespace {
struct Pci {
    const Host& host;
    bool ports;                               // x86 沒有 ECAM：0xCF8／0xCFC，只看得到前 256 個 byte，夠用
    volatile uint8_t* reg(uint32_t f, uint32_t o) const { // f = 匯流排 << 16 | 裝置 << 11 | 功能 << 8
        const uint64_t a = host.ecam + (uint64_t(f - (uint32_t(host.first) << 16)) << 4) + o;
        if (auto* p = phys::big(a)) return p;
        return phys::at(a, true);             // 那 2 MB 有一部分已經切小了
    }
    uint32_t get(uint32_t f, uint32_t o, uint8_t width = 4) const {
        if (!ports) {
            volatile uint8_t* p = reg(f, o);
            if (!p) return ~0u;
            return width == 1 ? *p : width == 2 ? *reinterpret_cast<volatile uint16_t*>(p) : *reinterpret_cast<volatile uint32_t*>(p);
        }
        sys::Msg m;
        sys::call(svc::kSlotPorts, abi::Method::PortOut, 0xCF8, 4, 0x80000000u | f | (o & 0xFC));
        return sys::invoke(&m, svc::kSlotPorts, abi::Method::PortIn, 0xCFC + (o & 3), width) == abi::Status::Ok ? uint32_t(m.mr[0]) : ~0u;
    }
    void set(uint32_t f, uint32_t o, uint32_t v, uint8_t width = 4) const {
        if (!ports) {
            volatile uint8_t* p = reg(f, o);
            if (!p) return;
            if (width == 2) *reinterpret_cast<volatile uint16_t*>(p) = uint16_t(v); else *reinterpret_cast<volatile uint32_t*>(p) = v;
            return;
        }
        sys::call(svc::kSlotPorts, abi::Method::PortOut, 0xCF8, 4, 0x80000000u | f | (o & 0xFC));
        sys::call(svc::kSlotPorts, abi::Method::PortOut, 0xCFC + (o & 3), width, v);
    }
    svc::Step step(uint32_t f, uint32_t o, uint8_t width, uint32_t value, uint32_t mask, uint32_t want) const {
        if (ports) return {f | o, svc::Space::PciConfig, width, 0, value, mask, want};
        return {host.ecam + (uint64_t(f - (uint32_t(host.first) << 16)) << 4) + o, svc::Space::Memory, width, 0, value, mask, want};
    }
};
constexpr uint32_t kIo = 1, kMem = 2, kMaster = 4, kNoIntx = 1 << 10;

// 量 BAR 有多大要先關掉位址解碼：只對 virtio 做，免得動到正在用的畫面
void measure(const Pci& pci, uint32_t f, svc::Device& d) {
    const uint32_t command = pci.get(f, 4, 2);
    pci.set(f, 4, command & ~(kIo | kMem | kMaster), 2);
    for (uint32_t i = 0; i < 6; ++i) {
        const uint32_t o = 0x10 + 4 * i, low = pci.get(f, o);
        const bool port = low & 1, wide = !port && (low & 6) == 4 && i < 5;
        const uint32_t high = wide ? pci.get(f, o + 4) : 0;
        pci.set(f, o, ~0u);
        uint64_t mask = pci.get(f, o) & (port ? ~3u : ~15u);
        pci.set(f, o, low);
        if (wide) { pci.set(f, o + 4, ~0u); mask |= uint64_t(pci.get(f, o + 4)) << 32; pci.set(f, o + 4, high); }
        else if (mask) mask |= port ? ~0xFFFFull : ~0ull << 32;
        const uint64_t size = mask ? ~mask + 1 : 0, base = (uint64_t(high) << 32 | low) & (port ? ~3ull : ~15ull);
        if (size && size <= 1u << 30 && base) d.region[i] = {base, uint32_t(size), port, {}};
        if (wide) ++i;
    }
    pci.set(f, 4, command, 2);
}
void virtio(const Pci& pci, uint32_t f, svc::Device& d) {
    const uint32_t id = d.device >= 0x1040 ? d.device - 0x1040u : pci.get(f, 0x2E, 2);
    if (!id || id > 63) return;
    name(d, "virtio:", id);
    measure(pci, f, d);
    uint32_t msix = 0, seen = 0;
    if (pci.get(f, 6, 2) & 1 << 4) {
        uint32_t at = pci.get(f, 0x34, 1) & 0xFC;
        for (int guard = 0; at >= 0x40 && guard < 48; ++guard) { // 串列可能繞圈
            const uint32_t kind = pci.get(f, at, 1), next = pci.get(f, at + 1, 1) & 0xFC;
            if (kind == 0x11 && pci.host.msi) {
                const uint32_t table = pci.get(f, at + 4);
                msix = at;
                d.msix_count = (pci.get(f, at + 2, 2) & 0x7FF) + 1;
                d.msix_region = table & 7;
                d.msix_offset = table & ~7u;
            } else if (kind == 9) {
                const uint32_t type = pci.get(f, at + 3, 1), region = pci.get(f, at + 4, 1);
                if (type >= 1 && type <= svc::Device::kParts && region < 6 && !(seen >> type & 1)) { // 同一種第一個最好（virtio 規格 4.1.4）
                    seen |= 1u << type;
                    auto& p = d.part[type - 1];
                    p.region = uint8_t(region);
                    p.offset = pci.get(f, at + 8);
                    p.length = pci.get(f, at + 12);
                    if (type == 2) d.notify_multiplier = pci.get(f, at + 16);
                }
            }
            at = next;
        }
    }
    for (auto& p : d.part) if (p.length && (d.region[p.region].port || p.offset > d.region[p.region].size || p.length > d.region[p.region].size - p.offset)) p = {}; // 超出去的不要
    if (d.msix_region > 5 || d.region[d.msix_region].port || uint64_t(d.msix_offset) + d.msix_count * 16ull > d.region[d.msix_region].size) d.msix_count = msix = 0;
    using D = svc::Device;
    if (d.part[D::Common].length >= 56 && d.part[D::Notify].length && d.part[D::Isr].length) {
        const uint64_t status = d.region[d.part[D::Common].region].base + d.part[D::Common].offset + 20;
        d.stop[d.stops++] = {status, svc::Space::Memory, 1, 0, 0, 0xFF, 0};
    } else if (d.region[0].port && d.region[0].size >= 24) {
        d.legacy = 1;
        d.stop[d.stops++] = {d.region[0].base + 18, svc::Space::Port, 1, 0, 0, 0xFF, 0};
    } else return; // 不知道怎麼用、怎麼停
    // 先請裝置停，再不讓它當 Bus Master；要用以前反過來打開
    const uint32_t on = kMem | (d.legacy ? kIo : 0) | kMaster | (msix ? kNoIntx : 0);
    d.stop[d.stops++] = pci.step(f, 4, 2, on & ~kMaster, kMaster, 0);
    d.start[d.starts++] = pci.step(f, 4, 2, on, kMaster, kMaster);
    if (msix) d.start[d.starts++] = pci.step(f, msix + 2, 2, 0x8000, 0xC000, 0x8000); // 打開 MSI-X，整體不遮；每一格由驅動自己開
    // 韌體可能只開了暫存器、沒開 Bus Master：現在就讓暫存器看得到，停機動作才做得了
    pci.set(f, 4, on & ~kMaster, 2);
}
} // namespace

bool scan_pci(const Host& host) {
    const Pci pci{host, !host.ecam};
    uint8_t queue[64];
    uint32_t n = 1;
    queue[0] = host.first;
    bool any = false;
    for (uint32_t q = 0; q < n; ++q) for (uint32_t dev = 0; dev < 32; ++dev) {
        uint32_t functions = 1;
        for (uint32_t fn = 0; fn < functions; ++fn) {
            const uint32_t f = uint32_t(queue[q]) << 16 | dev << 11 | fn << 8, id = pci.get(f, 0);
            if ((id & 0xFFFF) == 0xFFFF || !id) continue;
            any = true;
            const uint32_t type = pci.get(f, 0x0E, 1);
            if (!fn && type & 0x80) functions = 8;
            if ((type & 0x7F) == 1) { // 橋接：後面還有一條。號碼一定要往上，不然會繞圈
                const uint32_t second = pci.get(f, 0x19, 1);
                if (second > queue[q] && second <= host.last && n < sizeof queue) {
                    bool have = false;
                    for (uint32_t i = 0; i < n; ++i) have |= queue[i] == second;
                    if (!have) queue[n++] = uint8_t(second);
                }
            }
            if (known(svc::Bus::Pci, f, id)) continue;
            svc::Device* d = g_found.add();
            if (!d) continue;
            d->bus = svc::Bus::Pci;
            d->where = f;
            d->vendor = uint16_t(id);
            d->device = uint16_t(id >> 16);
            d->class_code = pci.get(f, 8) >> 8;
            d->coherent = host.coherent || pci.ports;
            name(*d, "pci:", d->vendor, d->device);
            const uint32_t pin = pci.get(f, 0x3D, 1);
            if (pci.ports || !host.ways) { // x86：韌體寫的號碼，APIC 模式不一定對
                d->irq = pci.get(f, 0x3C, 1);
            } else if (pin >= 1 && pin <= 4) { // 橋接後面的 pin 會轉，還沒處理：只認第一條匯流排
                for (uint32_t i = 0; i < host.ways && queue[q] == host.first; ++i)
                    if (host.way[i].child == (f & host.mask & 0xF800) && host.way[i].pin == pin) { d->irq = host.way[i].irq; d->irq_known = 1; }
            }
            if (d->vendor == 0x1AF4 && d->device >= 0x1000 && d->device <= 0x107F) virtio(pci, f, *d);
        }
    }
    return any;
}
