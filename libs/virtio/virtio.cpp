// Zeton libs/virtio（說明見 virtio.h）。暫存器的位置照 virtio 1.2 規格；舊版是 0.9.5
#include "virtio.h"
#include <zeton/sys.h>

namespace virtio {

namespace {
void fence() { // DMA 記憶體和暫存器之間的順序
#if defined(__x86_64__)
    asm volatile("mfence" ::: "memory");
#elif defined(__aarch64__)
    asm volatile("dsb sy" ::: "memory");
#else
    asm volatile("fence iorw, iorw" ::: "memory");
#endif
}
enum : uint64_t { // MMIO
    kMagic = 0x00, kVersion = 0x04, kFeatures = 0x10, kFeaturesSel = 0x14, kDriverFeatures = 0x20, kDriverFeaturesSel = 0x24, kPageSize = 0x28, kQueueSel = 0x30, kQueueMax = 0x34,
    kQueueNum = 0x38, kQueueAlign = 0x3C, kQueuePfn = 0x40, kQueueReady = 0x44, kNotify = 0x50, kIsr = 0x60, kIsrAck = 0x64, kStatus = 0x70, kDescLow = 0x80, kAvailLow = 0x90, kUsedLow = 0xA0, kMmioConfig = 0x100,
};
enum : uint64_t { // 新版 PCI 的 common
    cFeatureSel = 0, cFeature = 4, cDriverSel = 8, cDriver = 12, cMsixConfig = 16, cStatus = 20, cQueueSel = 22, cQueueSize = 24, cQueueVector = 26, cQueueEnable = 28, cQueueNotify = 30, cDesc = 32, cAvail = 40, cUsed = 48,
};
enum : uint64_t { // 舊版 PCI 的 port
    lFeatures = 0, lDriver = 4, lPfn = 8, lQueueSize = 12, lQueueSel = 14, lNotify = 16, lStatus = 18, lIsr = 19, lMsixConfig = 20, lQueueVector = 22,
};
} // namespace

uint32_t Device::rd(uint64_t reg, unsigned width) {
    if (port_) {
        sys::Msg m;
        return sys::invoke(&m, svc::kSlotPorts, abi::Method::PortIn, base_ + reg, width) == abi::Status::Ok ? uint32_t(m.mr[0]) : ~0u;
    }
    const uint64_t a = base_ + reg;
    return width == 1 ? *reinterpret_cast<volatile uint8_t*>(a) : width == 2 ? *reinterpret_cast<volatile uint16_t*>(a) : *reinterpret_cast<volatile uint32_t*>(a);
}
void Device::wr(uint64_t reg, unsigned width, uint32_t v) {
    if (port_) { sys::call(svc::kSlotPorts, abi::Method::PortOut, base_ + reg, width, v); return; }
    const uint64_t a = base_ + reg;
    if (width == 1) *reinterpret_cast<volatile uint8_t*>(a) = uint8_t(v);
    else if (width == 2) *reinterpret_cast<volatile uint16_t*>(a) = uint16_t(v);
    else *reinterpret_cast<volatile uint32_t*>(a) = v;
}
uint8_t Device::status() { return uint8_t(pci_ ? legacy_ ? rd(lStatus, 1) : rd(cStatus, 1) : rd(kStatus, 4)); }
void Device::status(uint8_t v) { if (pci_) wr(legacy_ ? uint64_t(lStatus) : uint64_t(cStatus), 1, v); else wr(kStatus, 4, v); }

bool Device::open() {
    const auto& i = info();
    if (i.magic != svc::kDriverMagic || !i.present) return false;
    pci_ = i.device.bus == svc::Bus::Pci;
    legacy_ = i.device.legacy;
    port_ = pci_ && legacy_;
    base_ = port_ ? i.device.region[0].base : pci_ ? part(svc::Device::Common) : i.region_va[0];
    if (!pci_) return i.region_va[0];
    return port_ || (i.region_va[i.device.part[svc::Device::Common].region] && i.region_va[i.device.part[svc::Device::Notify].region] && i.region_va[i.device.part[svc::Device::Isr].region]);
}
bool Device::reset(uint64_t timeout) {
    status(0);
    for (const uint64_t t0 = sys::now(); status();) if (sys::now() - t0 > timeout) return false;
    return true;
}
bool Device::negotiate(uint64_t wanted, uint64_t& got) {
    status(1);     // 看到它了
    status(1 | 2); // 會用它
    uint64_t have = 0;
    if (legacy_) have = pci_ ? rd(lFeatures, 4) : (wr(kFeaturesSel, 4, 0), rd(kFeatures, 4));
    else for (uint32_t k = 0; k < 2; ++k) {
        wr(pci_ ? uint64_t(cFeatureSel) : uint64_t(kFeaturesSel), 4, k);
        have |= uint64_t(rd(pci_ ? uint64_t(cFeature) : uint64_t(kFeatures), 4)) << (32 * k);
    }
    got = have & (wanted | (legacy_ ? 0 : kVersion1));
    if (legacy_) {
        if (pci_) wr(lDriver, 4, uint32_t(got));
        else { wr(kDriverFeaturesSel, 4, 0); wr(kDriverFeatures, 4, uint32_t(got)); wr(kPageSize, 4, 4096); }
        return true; // 舊版沒有「談好了」這一步
    }
    if (!(got & kVersion1)) return false;
    for (uint32_t k = 0; k < 2; ++k) {
        wr(pci_ ? uint64_t(cDriverSel) : uint64_t(kDriverFeaturesSel), 4, k);
        wr(pci_ ? uint64_t(cDriver) : uint64_t(kDriverFeatures), 4, uint32_t(got >> (32 * k)));
    }
    status(1 | 2 | 8);
    return status() & 8;
}
bool Device::ready() {
    if (pci_ && info().device.msix_count) { // 改設定的中斷不用
        const uint64_t reg = legacy_ ? uint64_t(lMsixConfig) : uint64_t(cMsixConfig);
        wr(reg, 2, 0xFFFF);
        if (info().irq == svc::IrqKind::Message) { // MSI-X 第 0 格：寫哪裡、寫什麼、不遮
            auto* e = reinterpret_cast<volatile uint32_t*>(info().region_va[info().device.msix_region] + info().device.msix_offset);
            if (!info().region_va[info().device.msix_region]) return false;
            e[0] = uint32_t(info().irq_addr); e[1] = uint32_t(info().irq_addr >> 32); e[2] = info().irq_data; e[3] = 0;
        }
    }
    fence();
    status(legacy_ ? 1 | 2 | 4 : 1 | 2 | 8 | 4);
    return !(status() & 0xC0) && status() & 4;
}
void Device::give_up() { status(status() | 0x80); }
uint32_t Device::interrupt() {
    if (pci_) return legacy_ ? rd(lIsr, 1) : *reinterpret_cast<volatile uint8_t*>(part(svc::Device::Isr));
    const uint32_t v = rd(kIsr, 4);
    wr(kIsrAck, 4, v & 3);
    return v;
}
uint8_t Device::config8(uint32_t at) {
    if (!pci_) return uint8_t(*reinterpret_cast<volatile uint8_t*>(base_ + kMmioConfig + at));
    if (port_) return uint8_t(rd((info().device.msix_count ? 24 : 20) + at, 1)); // 打開 MSI-X 時多兩個暫存器
    if (at >= info().device.part[svc::Device::Config].length) return 0;
    return *reinterpret_cast<volatile uint8_t*>(part(svc::Device::Config) + at);
}
void Device::config8(uint32_t at, uint8_t v) {
    if (!pci_) *reinterpret_cast<volatile uint8_t*>(base_ + kMmioConfig + at) = v;
    else if (port_) wr((info().device.msix_count ? 24 : 20) + at, 1, v);
    else if (at < info().device.part[svc::Device::Config].length) *reinterpret_cast<volatile uint8_t*>(part(svc::Device::Config) + at) = v;
    fence();
}
uint32_t Device::config32(uint32_t at) { // 一個 byte 一個 byte：不管對齊、不管哪一種傳輸
    if (!pci_) return *reinterpret_cast<volatile uint32_t*>(base_ + kMmioConfig + at);
    uint32_t v = 0;
    for (int i = 4; i--;) v = v << 8 | config8(at + unsigned(i));
    return v;
}
uint64_t Device::config64(uint32_t at) { // 兩半之間可能剛好變了：讀到兩次一樣為止
    for (int i = 0; i < 16; ++i) {
        const uint32_t high = config32(at + 4), low = config32(at);
        if (config32(at + 4) == high) return uint64_t(high) << 32 | low;
    }
    return 0;
}

bool Queue::setup(Device& d, uint16_t index, uint32_t at, uint32_t room, uint16_t want) {
    d_ = &d;
    index_ = index;
    next_ = seen_ = 0;
    sane_ = true;
    const bool pci = d.pci_, old = d.legacy_;
    if (pci) d.wr(old ? uint64_t(lQueueSel) : uint64_t(cQueueSel), 2, index); else d.wr(kQueueSel, 4, index);
    const uint32_t most = pci ? d.rd(old ? uint64_t(lQueueSize) : uint64_t(cQueueSize), 2) : d.rd(kQueueMax, 4);
    if (!most || most > 32768 || most & (most - 1)) return false;
    size_ = uint16_t(most < want || (pci && old) ? most : want); // 舊版 PCI：格數由裝置決定
    // desc、avail，下一頁開始是 used（舊版規定這樣放，新版也可以）
    const uint32_t avail = size_ * 16u, used = (avail + 6 + 2u * size_ + 4095) & ~4095u, end = used + 6 + 8u * size_;
    if (end > room) return false;
    auto* p = Device::memory<volatile uint8_t>(at);
    for (uint32_t i = 0; i < end; ++i) p[i] = 0;
    desc_ = Device::memory<Desc>(at);
    avail_ = Device::memory<volatile uint16_t>(at + avail);
    used_ = Device::memory<volatile uint16_t>(at + used);
    fence();
    const uint64_t a = d.phys(at);
    auto wide = [&](uint64_t reg, uint64_t v) { d.wr(reg, 4, uint32_t(v)); d.wr(reg + 4, 4, uint32_t(v >> 32)); };
    const bool msix = pci && d.info().irq == svc::IrqKind::Message;
    if (old) {
        if (a >> 44) return false; // 只有 32 位元的頁號
        if (pci) {
            d.wr(lPfn, 4, uint32_t(a >> 12));
            if (msix) { d.wr(lQueueVector, 2, 0); if (d.rd(lQueueVector, 2) != 0) return false; }
            return d.rd(lPfn, 4) == uint32_t(a >> 12);
        }
        d.wr(kQueueNum, 4, size_);
        d.wr(kQueueAlign, 4, 4096);
        d.wr(kQueuePfn, 4, uint32_t(a >> 12));
        return d.rd(kQueuePfn, 4) == uint32_t(a >> 12);
    }
    if (pci) {
        d.wr(cQueueSize, 2, size_);
        if (d.rd(cQueueSize, 2) != size_) return false;
        d.wr(cQueueVector, 2, msix ? 0 : 0xFFFF);
        if (msix && d.rd(cQueueVector, 2) != 0) return false; // 裝置沒有中斷可以分
        wide(cDesc, a); wide(cAvail, a + avail); wide(cUsed, a + used);
        const auto& n = d.info().device.part[svc::Device::Notify];
        const uint64_t off = uint64_t(d.rd(cQueueNotify, 2)) * d.info().device.notify_multiplier;
        if (off + 2 > n.length) return false;
        notify_ = d.part(svc::Device::Notify) + off;
        d.wr(cQueueEnable, 2, 1);
        return d.rd(cQueueEnable, 2) == 1;
    }
    d.wr(kQueueNum, 4, size_);
    wide(kDescLow, a); wide(kAvailLow, a + avail); wide(kUsedLow, a + used);
    d.wr(kQueueReady, 4, 1);
    return d.rd(kQueueReady, 4) == 1;
}
void Queue::push(uint16_t head) { // avail：flags、idx、ring[]
    avail_[2 + next_ % size_] = head;
    fence();
    avail_[1] = ++next_;
}
void Queue::kick() {
    fence();
    if (!d_->pci_) d_->wr(kNotify, 4, index_);
    else if (d_->legacy_) d_->wr(lNotify, 2, index_);
    else *reinterpret_cast<volatile uint16_t*>(notify_) = index_;
}
bool Queue::pop(uint16_t& head, uint32_t& len) { // used：flags、idx、{ id u32, len u32 }[]
    const uint16_t now = used_[1];
    if (now == seen_) return false;
    if (uint16_t(now - seen_) > size_) return sane_ = false; // 比放進去的還多
    fence();
    const auto* e = reinterpret_cast<const volatile uint32_t*>(used_ + 2) + 2 * (seen_ % size_);
    const uint32_t id = e[0];
    len = e[1];
    ++seen_;
    if (id >= size_) return sane_ = false;
    head = uint16_t(id);
    return true;
}

} // namespace virtio
