// Zeton z-init — 裝置（階段二 §8.1、§8.5）：替 z-devd 對映要看的地方、收它的回報、照 Step 停下裝置
//
// 裝置的實體位址都在核心交出來的裝置 Untyped 裡。要哪一頁才一路對半切到那一頁，切過的記在共用的頁：換人接手接著用。
// 每切一次先記「用掉兩格」、再切、最後才記「切好了」。死在中間：下一個人看到沒切好，把那一塊收回來重切，浪費兩格而已。
#include "init.h"

namespace zeton::zi {

namespace {
struct Split {
    uint64_t base;
    uint32_t slot;            // 它的 Untyped 在哪一格
    uint16_t child;           // 切成兩半：前一半是第幾筆（後一半是下一筆）；0 = 沒切
    uint8_t bits, leaf;       // leaf = 1：整塊變成一個頁框，在 kDeviceFrame + 第幾筆
};
static_assert(sizeof(Split) == 16);
constexpr uint32_t kTableBytes = 6 * kPage, kSplitBytes = 4 * kPage;
struct Devices {
    volatile uint32_t count, finished, splits, _pad;
    volatile uint8_t owner[svc::kMaxDevices];        // 給了第幾支服務（從 1 算起）；0 = 沒有人用
    struct Bound {                                   // 第 n 支驅動（kDma）
        volatile uint64_t irq_addr;
        volatile uint32_t irq_data;
        volatile uint8_t irq, running, _pad[2];      // irq：0 = 還沒配，不然是 IrqKind + 1；running = 1：裝置可能還在讀寫那塊記憶體
    } bound[kMaxDma];
    svc::Device d[svc::kMaxDevices];
};
static_assert(sizeof(Devices) <= kTableBytes && (kMaxSplits + 1) * sizeof(Split) <= kSplitBytes && (kTableBytes + kSplitBytes) / kPage + 1 == kDevicePageCount);
Devices& all() { return *reinterpret_cast<Devices*>(kDevicesVa); }
Split& split(uint32_t i) { return reinterpret_cast<Split*>(kDevicesVa + kTableBytes)[i]; } // 從 1 算起
svc::DevicePage& page() { return *reinterpret_cast<svc::DevicePage*>(kDevicesVa + kTableBytes + kSplitBytes); }
constexpr uint32_t kReportPage = kDevicePages + kDevicePageCount - 1;

bool no_room() { g_why = "too many pieces of device memory"; return false; }
uint32_t root_for(uint64_t phys) {
    for (uint32_t i = 1; i <= all().splits; ++i)
        if (const Split& s = split(i); s.slot && s.slot < kSharedUt && phys >> s.bits == s.base >> s.bits) return i; // 核心給的那幾格才是最上面的
    for (uint32_t i = 0; i < g_info->untyped_count; ++i) {
        const auto& u = g_info->untyped[i];
        if (!u.device || phys >> u.size_bits != u.base >> u.size_bits) continue;
        const uint32_t n = all().splits + 1;
        if (n >= kMaxSplits) return no_room(), 0;
        split(n) = {u.base, u.slot, 0, u.size_bits, 0};
        svc::fence();
        all().splits = n;
        return n;
    }
    g_why = "that address is not a device";
    return 0;
}
// 切，或變成頁框。上一個人可能死在中間：那一塊用掉了、卻沒有記錄，收回來再做一次
bool carve(uint32_t from, Type t, unsigned bits, uint32_t slot, uint32_t n) {
    for (int k = 0; k < 2; ++k) {
        if (call(from, Method::Retype, t, bits, kSelf, slot, n) == Status::Ok) return true;
        call(kSelf, Method::Revoke, from);
    }
    g_why = "cannot split device memory";
    return false;
}
} // namespace

bool devices_map() {
    for (uint32_t i = 0; i < kDevicePageCount; ++i)
        if (!map_copy(g_own, 0, kDevicePages + i, kDevicesVa + i * kPage, R | W)) return false;
    return true;
}

bool device_frame(uint64_t phys, unsigned bits, DeviceFrame& out) {
    uint32_t i = root_for(phys);
    if (!i) return false;
    for (;;) {
        Split& s = split(i);
        if (!s.leaf && s.bits == bits) {
            if (s.child) return g_why = "part of it is in use already", false;
            if (!carve(s.slot, Type::Frame, bits, kDeviceFrame + i, 1)) return false;
            svc::fence();
            s.leaf = 1;
        }
        if (s.leaf) { out = {kDeviceFrame + i, s.bits, s.base}; return true; }
        if (s.bits < bits) return g_why = "that device memory is too small", false;
        if (!s.child) {
            const uint32_t n = all().splits + 1;
            if (n + 1 >= kMaxSplits) return no_room();
            const uint8_t half = uint8_t(s.bits - 1);
            split(n) = {s.base, kDeviceSplit + n, 0, half, 0};
            split(n + 1) = {s.base + (1ull << half), kDeviceSplit + n + 1, 0, half, 0};
            svc::fence();
            all().splits = n + 1;
            if (!carve(s.slot, Type::Untyped, half, kDeviceSplit + n, 2)) return false;
            svc::fence();
            s.child = uint16_t(n);
        }
        i = s.child + uint32_t(phys >> (s.bits - 1) & 1);
    }
}

// ---- z-devd ----
bool devices_give(int id, Space& sp) {
    if (!(g_services[id].need & kNeedDevices)) return true;
    if (g_info->arch == 0 && call(base(id) + kCNode, Method::Mint, svc::kSlotPorts, kSelf, abi::kSlotIoPort, R | W, 0xCF8 | 0xCFF << 16) != Status::Ok) return g_why = "cannot give the PCI ports", false;
    return map_copy(sp, kDeviceWindow + svc::kBigWindows + svc::kSmallWindows, kReportPage, svc::kDevicePageVa, R | W); // 順便把小窗口的頁表建好
}
void devices_take_back(int id) {
    if (!(g_services[id].need & kNeedDevices)) return;
    for (uint32_t i = 0; i <= svc::kBigWindows + svc::kSmallWindows; ++i) call(kSelf, Method::Delete, kDeviceWindow + i);
}
static bool give_window(int id, uint64_t phys, uint32_t window, bool write) {
    if (window >= svc::kBigWindows + svc::kSmallWindows) return false;
    const bool big = window < svc::kBigWindows;
    call(kSelf, Method::Delete, kDeviceWindow + window);
    DeviceFrame f;
    if (const FileInfo* dtb = find_file("dtb"); dtb && !big && !write && phys >= dtb->phys && phys < dtb->phys + dtb->pages * kPage) f = {dtb->slot + uint32_t((phys - dtb->phys) / kPage), 12, phys};
    else if (!device_frame(phys, big ? 21 : 12, f) || f.bits != (big ? 21u : 12u)) return false;
    Space sp{base(id) + kSpace, base(id) + kUt, 0, 0};
    const uint64_t va = big ? svc::kBigWindowVa + (uint64_t(window) << 21) : svc::kSmallWindowVa + (window - svc::kBigWindows) * kPage;
    return map_copy(sp, kDeviceWindow + window, f.slot, va, write ? R | W : R);
}
static bool take_report() {
    svc::Device d; // 先抄出來再檢查
    const auto* from = reinterpret_cast<const volatile uint8_t*>(&page().device);
    for (size_t i = 0; i < sizeof d; ++i) reinterpret_cast<uint8_t*>(&d)[i] = from[i];
    d.kind[sizeof d.kind - 1] = 0;
    for (char* p = d.kind; *p; ++p) if (*p <= ' ' || *p > 126) return false;
    if (!d.kind[0] || d.stops > svc::kMaxSteps || d.starts > svc::kMaxSteps || d.bus == svc::Bus::None || d.bus > svc::Bus::Mmio) return false;
    uint32_t i = 0;
    while (i < all().count && (all().d[i].bus != d.bus || all().d[i].where != d.where)) ++i;
    if (i == svc::kMaxDevices) return false;
    if (i < all().count) { all().d[i] = d; return true; } // 又報一次
    all().d[i] = d;
    svc::fence();
    all().count = i + 1;
    return true;
}
void on_device(int id, const Msg& m) {
    Msg r;
    bool ok = g_services[id].need & kNeedDevices;
    if (ok) switch (svc::DeviceOp(m.mr[0])) {
    case svc::DeviceOp::Info: r.mr[0] = g_info->acpi_rsdp; r.mr[1] = g_info->dtb; r.mr[2] = g_info->arch; break;
    case svc::DeviceOp::Map: ok = give_window(id, m.mr[1], uint32_t(m.mr[2]), m.mr[3]); break;
    case svc::DeviceOp::Report: ok = take_report(); break;
    case svc::DeviceOp::Known:
        ok = false;
        for (uint32_t i = 0; i < all().count; ++i) if (const auto& d = all().d[i]; uint64_t(d.bus) == m.mr[1] && d.where == m.mr[2] && (d.vendor | uint32_t(d.device) << 16) == m.mr[3]) ok = true;
        break;
    case svc::DeviceOp::Finished:
        if (!all().finished) Line().s("[z-init] ").d(all().count).s(" devices, ").d(all().splits).s(" pieces of device memory").end();
        all().finished = all().finished + 1;
        break;
    default: ok = false;
    }
    r.tag = uint64_t(!ok) << 32 | 3;
    ipc(Op::Reply, 0, r);
}

uint32_t device_count() { return all().count; }
const svc::Device& device_at(uint32_t i) { return all().d[i]; }
bool devices_finished() { return all().finished; }
uint32_t device_rounds() { return all().finished; }

int device_owner(uint32_t i) { return all().owner[i] ? int(all().owner[i]) - 1 : -1; }

// ---- 照著做 ----
namespace {
constexpr uint32_t kPciAddress = 0xCF8, kPciData = 0xCFC;
struct At { // 一個暫存器：做完要放掉對映
    const svc::Step& s;
    volatile uint8_t* p = nullptr;
    uint32_t frame = 0;
    bool open() {
        if (s.width != 1 && s.width != 2 && s.width != 4) return false;
        if (s.addr & (s.width - 1)) return false;
        if (s.space != svc::Space::Memory) return g_info->arch == 0;
        DeviceFrame f;
        if (!device_frame(s.addr, 12, f)) return false;
        const uint64_t va = f.bits == 12 ? kStepVa : kStepVa + (1ull << 21);
        if (!map(g_own, f.slot, va, R | W)) return false;
        frame = f.slot;
        p = reinterpret_cast<volatile uint8_t*>(va + (s.addr - f.base));
        return true;
    }
    void close() { if (frame) call(g_own.space, Method::Unmap, frame); }
    void config() { call(abi::kSlotIoPort, Method::PortOut, kPciAddress, 4, 0x80000000u | (uint32_t(s.addr) & 0xFFFFFC)); }
    uint64_t port() { if (s.space == svc::Space::PciConfig) { config(); return kPciData + (s.addr & 3); } return s.addr; }
    uint32_t read() {
        if (p) return s.width == 1 ? *p : s.width == 2 ? *reinterpret_cast<volatile uint16_t*>(p) : *reinterpret_cast<volatile uint32_t*>(p);
        Msg r;
        const uint64_t at = port();
        return invoke(&r, abi::kSlotIoPort, Method::PortIn, at, s.width) == Status::Ok ? uint32_t(r.mr[0]) : ~0u;
    }
    void write(uint32_t v) {
        if (!p) { const uint64_t at = port(); call(abi::kSlotIoPort, Method::PortOut, at, s.width, v); return; }
        if (s.width == 1) *p = uint8_t(v);
        else if (s.width == 2) *reinterpret_cast<volatile uint16_t*>(p) = uint16_t(v);
        else *reinterpret_cast<volatile uint32_t*>(p) = v;
    }
};
} // namespace
bool device_steps(const svc::Step* s, uint32_t n, const char** why) {
    for (uint32_t i = 0; i < n; ++i) {
        At at{s[i]};
        if (!at.open()) return *why = "cannot reach its registers", false;
        at.write(s[i].value);
        bool good = !s[i].mask;
        for (const uint64_t t0 = now(); !good && now() - t0 < 100 * ms();) good = (at.read() & s[i].mask) == s[i].want;
        at.close();
        if (!good) return *why = "it does not stop", false;
    }
    return true;
}

// ---- 驅動（§8.5）：DMA 記憶體不屬於服務，裝置停好以後才能再用 ----
namespace {
uint32_t dma_slot(int id) { return kDma + uint32_t(g_services[id].dma_index) * kDmaEach; }
int device_for(int id) { // 上次給它的那個；沒有就挑一個沒人用、而且停得下來的
    for (uint32_t i = 0; i < all().count; ++i) if (all().owner[i] == id + 1) return int(i);
    for (uint32_t i = 0; i < all().count; ++i) {
        if (all().owner[i] || !all().d[i].stops || !all().d[i].coherent || // 和 cache 不一致的還不會用：核心不能把 RAM 對映成不快取
             !eq(all().d[i].kind, g_services[id].device)) continue;
        all().owner[i] = uint8_t(id + 1);
        return int(i);
    }
    return -1;
}
void bind_irq(int id, const svc::Device& d, Devices::Bound& b) {
    const uint32_t irq = dma_slot(id);
    if (!b.irq) {
        call(kSelf, Method::Delete, irq); // 前一隻可能死在中間
        Msg r;
        svc::IrqKind kind = svc::IrqKind::Poll;
        if (d.msix_count && invoke(&r, abi::kSlotIrqControl, Method::GetMsi, irq) == Status::Ok) { kind = svc::IrqKind::Message; b.irq_addr = r.mr[0]; b.irq_data = uint32_t(r.mr[1]); }
        else if (!d.msix_count && d.irq_known && call(abi::kSlotIrqControl, Method::IrqGet, d.irq, irq) == Status::Ok) kind = svc::IrqKind::Line; // 別人在用同一條線：輪詢
        svc::fence();
        b.irq = uint8_t(uint32_t(kind) + 1);
    }
    if (svc::IrqKind(b.irq - 1) == svc::IrqKind::Poll) return;
    if (call(irq, Method::IrqBind, base(id) + kServiceNote, svc::kBitDevice) != Status::Ok || call(base(id) + kCNode, Method::Copy, svc::kSlotIrq, kSelf, irq) != Status::Ok) b.irq = uint8_t(svc::IrqKind::Poll) + 1;
}
} // namespace
bool drivers_init() {
    const Space ram{0, biggest_ram(), 0, 0};
    for (int id = 0; id < g_count; ++id) {
        const Service& s = g_services[id];
        if (s.dma_index < 0) continue;
        const uint32_t slot = dma_slot(id);
        if (!make(ram, Type::Untyped, 12 + unsigned(__builtin_ctz(s.dma)), slot + 1)) return false; // 一整塊切開，所以實體上連續
        if (call(slot + 1, Method::Retype, Type::Frame, 12, kSelf, slot + 2, s.dma) != Status::Ok) return g_why = "no memory for a driver", false;
    }
    return true;
}
// PS/2 鍵盤（x86）：兩個 port 分開給，中間的 0x61–0x63 碰不到。沒有中斷線也照給：它每秒會看一次
bool ps2_give(int id) {
    if (!(g_services[id].need & kNeedPs2) || g_info->arch != 0) return true;
    const uint32_t cn = base(id) + kCNode;
    if (call(cn, Method::Mint, svc::kSlotPs2Data, kSelf, abi::kSlotIoPort, R | W, 0x60 | 0x60 << 16) != Status::Ok || call(cn, Method::Mint, svc::kSlotPs2Command, kSelf, abi::kSlotIoPort, R | W, 0x64 | 0x64 << 16) != Status::Ok)
        return g_why = "cannot give the keyboard ports", false;
    const Status s = call(abi::kSlotIrqControl, Method::IrqGet, 1, kPs2Irq);
    if ((s == Status::Ok || s == Status::SlotBusy) && call(kPs2Irq, Method::IrqBind, base(id) + kServiceNote, svc::kBitDevice) == Status::Ok) call(cn, Method::Copy, svc::kSlotPs2Irq, kSelf, kPs2Irq);
    return true;
}
bool driver_memory(int id) { // 這一塊以前可能給過別支，大小也不同：整塊 1 MB 留著，重新切
    const Service& s = g_services[id];
    if (s.dma_index < 0) return true;
    const uint32_t slot = dma_slot(id);
    if (!ensure(biggest_ram(), Type::Untyped, 20, slot + 1, 1)) return false;
    call(kSelf, Method::Revoke, slot + 1);
    return call(slot + 1, Method::Retype, Type::Frame, 12, kSelf, slot + 2, s.dma) == Status::Ok || (g_why = "no memory for a driver", false);
}
bool driver_free(int id) {
    const Service& s = g_services[id];
    if (s.dma_index < 0) return true;
    auto& b = all().bound[s.dma_index];
    if (!driver_take_back(id)) return false;
    call(kSelf, Method::Delete, dma_slot(id));
    b.irq = 0;
    for (uint32_t i = 0; i < all().count; ++i) if (all().owner[i] == id + 1) all().owner[i] = 0;
    call(kSelf, Method::Revoke, dma_slot(id) + 1);
    return true;
}
bool driver_give(int id, Space& sp) {
    const Service& s = g_services[id];
    if (s.dma_index < 0) return true;
    svc::Driver info{};
    info.magic = svc::kDriverMagic;
    if (const int i = device_for(id); i >= 0) {
        const svc::Device& d = all().d[i];
        auto& b = all().bound[s.dma_index];
        info.present = 1;
        info.device = d;
        info.dma_size = s.dma * uint32_t(kPage);
        Msg r;
        if (invoke(&r, dma_slot(id) + 2, Method::GetPhys) != Status::Ok) return g_why = "no DMA memory", false;
        info.dma_phys = r.mr[0];
        uint32_t used = 0;
        for (uint32_t k = 0; k < svc::kMaxRegions; ++k) {
            const auto& g = d.region[k];
            if (!g.size) continue;
            if (g.port) {
                call(base(id) + kCNode, Method::Mint, svc::kSlotPorts, kSelf, abi::kSlotIoPort, R | W, uint32_t(g.base & 0xFFFF) | uint32_t((g.base + g.size - 1) & 0xFFFF) << 16);
                continue;
            }
            const uint64_t first = g.base & ~(kPage - 1), pages = (g.base + g.size - first + kPage - 1) / kPage;
            if (used + pages > kSlotsPer - kRegionCopy) continue; // 太大的不給：驅動會說它不能用
            for (uint64_t p = 0; p < pages; ++p) {
                DeviceFrame f;
                if (!device_frame(first + p * kPage, 12, f) || f.bits != 12) return false;
                if (!map_copy(sp, base(id) + kRegionCopy + used++, f.slot, svc::kRegionVa + (uint64_t(k) << 20) + p * kPage, R | W)) return false;
            }
            info.region_va[k] = svc::kRegionVa + (uint64_t(k) << 20) + (g.base - first);
        }
        for (uint32_t p = 0; p < s.dma; ++p) if (!map(sp, dma_slot(id) + 2 + p, svc::kDmaVa + p * kPage, R | W)) return false;
        bind_irq(id, d, b);
        info.irq = svc::IrqKind(b.irq - 1);
        info.irq_addr = b.irq_addr;
        info.irq_data = b.irq_data;
        b.running = 1; // 從現在起裝置可能會動那塊記憶體
        svc::fence();
        if (const char* why; !device_steps(d.start, d.starts, &why)) return g_why = why, false;
    }
    return new_page(sp, svc::kDriverVa, R, reinterpret_cast<const uint8_t*>(&info), sizeof info);
}
bool driver_take_back(int id) {
    const Service& s = g_services[id];
    if (s.dma_index < 0) return true;
    auto& b = all().bound[s.dma_index];
    if (b.running) {
        const int i = device_for(id);
        const char* why = "";
        if (i >= 0 && !device_steps(all().d[i].stop, all().d[i].stops, &why)) {
            Line().s("[z-init] ").s(s.name).s(": the device did not stop (").s(why).s("), its memory is not reused").end();
            return false;
        }
        b.running = 0;
    }
    for (uint32_t p = 0; p < s.dma; ++p) call(g_own.space, Method::Unmap, dma_slot(id) + 2 + p);
    return true;
}

} // namespace zeton::zi
