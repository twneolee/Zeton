// z-devd — class devd：z-devd.scxml，找裝置、回報給 z-init（階段二 §8.1）。只探測，不給東西
#include "devd.h"

ZT_CHART("z-devd.scxml")

Found g_found;
svc::Device* Found::add() {
    if (count == svc::kMaxDevices) return ++lost, nullptr;
    d[count] = svc::Device{};
    return &d[count++];
}
void name(svc::Device& d, const char* a, uint32_t x) {
    uint32_t n = 0;
    for (; a[n]; ++n) d.kind[n] = a[n];
    char t[10];
    int k = 0;
    do t[k++] = char('0' + x % 10); while (x /= 10);
    while (k) d.kind[n++] = t[--k];
    d.kind[n] = 0;
}
void name(svc::Device& d, const char* a, uint32_t x, uint32_t y) {
    uint32_t n = 0;
    for (; a[n]; ++n) d.kind[n] = a[n];
    for (int k = 4; k--;) d.kind[n++] = "0123456789abcdef"[x >> (4 * k) & 15];
    d.kind[n++] = ':';
    for (int k = 4; k--;) d.kind[n++] = "0123456789abcdef"[y >> (4 * k) & 15];
    d.kind[n] = 0;
}

// 對 z-init 做 Call。它換人接手時會被打斷：重送同一個就好，報兩次只算一個
static bool ask(svc::DeviceOp op, sys::Msg& m) {
    const uint64_t a = m.mr[1], b = m.mr[2], c = m.mr[3];
    for (;;) {
        m.tag = uint64_t(svc::kCallDevice) << 32 | 4;
        m.mr[0] = uint64_t(op); m.mr[1] = a; m.mr[2] = b; m.mr[3] = c;
        const auto s = sys::ipc(abi::Op::Call, svc::kSlotInit, m);
        if (s == abi::Status::Aborted) continue;
        return s == abi::Status::Ok && !(m.tag >> 32);
    }
}

bool known(svc::Bus bus, uint64_t where, uint32_t id) {
    sys::Msg m;
    m.mr[1] = uint64_t(bus); m.mr[2] = where; m.mr[3] = id;
    return ask(svc::DeviceOp::Known, m);
}

namespace phys {
struct Window { uint64_t base; bool on, write; uint32_t used; };
static Window g_w[svc::kBigWindows + svc::kSmallWindows];
static uint32_t g_clock;
static volatile uint8_t* look(uint64_t addr, bool large, bool write) {
    const uint64_t size = large ? 2u << 20 : 4096, base = addr & ~(size - 1);
    const uint32_t from = large ? 0 : svc::kBigWindows, to = large ? svc::kBigWindows : svc::kBigWindows + svc::kSmallWindows;
    uint32_t pick = from;
    for (uint32_t i = from; i < to; ++i) {
        if (g_w[i].on && g_w[i].base == base && (g_w[i].write || !write)) { pick = i; break; }
        if (g_w[i].used < g_w[pick].used) pick = i;
    }
    Window& w = g_w[pick];
    if (!w.on || w.base != base || (write && !w.write)) {
        sys::Msg m;
        m.mr[1] = base; m.mr[2] = pick; m.mr[3] = write;
        w = {base, false, write, 0};
        if (!ask(svc::DeviceOp::Map, m)) return nullptr;
        w.on = true;
    }
    w.used = ++g_clock;
    return reinterpret_cast<volatile uint8_t*>(large ? svc::kBigWindowVa + (uint64_t(pick) << 21) : svc::kSmallWindowVa + (pick - svc::kBigWindows) * 4096ull) + (addr - base);
}
volatile uint8_t* at(uint64_t addr, bool write) { return look(addr, false, write); }
volatile uint8_t* big(uint64_t addr) { return look(addr, true, true); }
uint8_t u8(uint64_t addr) { auto* p = at(addr); return p ? *p : 0; }
uint32_t u32(uint64_t addr) { uint32_t v = 0; for (int i = 4; i--;) v = v << 8 | u8(addr + unsigned(i)); return v; }
uint64_t u64(uint64_t addr) { return u32(addr) | uint64_t(u32(addr + 4)) << 32; }
}

class devd {
    Host host{};                      // 表上寫的 PCI 控制器
    uint32_t arch = 0;

  public:
    ZT_ENTER(devd, tables) {          // 讀表：ACPI 只看 PCI 在哪裡；DTB 另外有 virtio-mmio
        g_found.count = g_found.lost = 0;
        host = Host{};
        sys::Msg m;
        if (!ask(svc::DeviceOp::Info, m)) return zt::post("error.table");
        const uint64_t rsdp = m.mr[0], dtb = m.mr[1];
        arch = uint32_t(m.mr[2]);
        bool pci = false;
        const bool good = arch ? read_dtb(dtb, arch, host, pci) : read_acpi(rsdp, host);
        if (!arch && !host.ecam) host = Host{0, 0, 255, 1, 1, 0, {}, 0}; // x86 一定有 0xCF8／0xCFC 可以試
        if (arch && !pci) host.last = 0, host.ecam = 0;
        host.msi = !arch;
        zt::post(good ? "done" : "error.table");
    }
    ZT_ENTER(devd, pci) { zt::post((!arch || host.ecam) && scan_pci(host) ? "done" : "error.pci"); }
    ZT_ENTER(devd, reporting) {       // 一個一個報，z-init 收下才報下一個
        uint32_t lost = g_found.lost;
        for (uint32_t i = 0; i < g_found.count; ++i) {
            reinterpret_cast<svc::DevicePage*>(svc::kDevicePageVa)->device = g_found.d[i];
            sys::Msg m;
            if (!ask(svc::DeviceOp::Report, m)) ++lost;
        }
        sys::Msg m;
        ask(svc::DeviceOp::Finished, m);
        if (lost) zt::log("the device table is full, some devices were not reported");
        zt::post(lost ? "error.full" : "done");
    }
    ZT_ENTER(devd, idle) {}
};

int main() { return zt::run<devd>(); }
