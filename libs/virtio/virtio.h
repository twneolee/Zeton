// Zeton libs/virtio — 驅動共用的 virtio 層（階段二 §8.3）：四種傳輸（PCI、MMIO，各有新版、舊版），只做 split ring
//
// 一支驅動只有一個裝置。第一件事一定是重設：韌體可能還讓它開著。
// 裝置回報的索引、長度都不可信：超出範圍就當成裝置壞了（broken()）。
#pragma once
#include <stdint.h>
#include <zeton/device.h>

namespace virtio {
using namespace zeton;

struct Desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
constexpr uint16_t kNext = 1, kWrite = 2; // kWrite：裝置寫的
constexpr uint64_t kVersion1 = 1ull << 32;

class Device {
  public:
    bool open();                                  // 讀 z-init 給的那一頁。false = 沒有裝置
    bool reset(uint64_t timeout_ticks);           // 停下來。false = 停不下來
    bool negotiate(uint64_t wanted, uint64_t& got); // 認得它、談好功能，讀回來確認它接受。舊版只有低 32 位元
    bool ready();                                 // 佇列排好了：告訴它可以開始
    void give_up();                               // 告訴它我們不用它了（FAILED）
    bool broken() { const uint8_t s = status(), on = legacy_ ? 7 : 15; return s & 0xC0 || (s & on) != on; } // 它說要重設，或自己重設過。舊版沒有 8（FEATURES_OK）
    uint8_t config8(uint32_t at);
    void config8(uint32_t at, uint8_t v);
    uint32_t config32(uint32_t at);
    uint64_t config64(uint32_t at);
    uint32_t interrupt();                         // 線的中斷：讀掉原因（讀了線才會放開）
    const svc::Driver& info() const { return *reinterpret_cast<const svc::Driver*>(svc::kDriverVa); }
    bool legacy() const { return legacy_; }
    // DMA 記憶體：驅動看到的位址 ↔ 裝置看到的位址
    template <class T> static T* memory(uint32_t at) { return reinterpret_cast<T*>(svc::kDmaVa + at); }
    uint64_t phys(uint32_t at) const { return info().dma_phys + at; }

  private:
    friend class Queue;
    uint8_t status();
    void status(uint8_t v);
    uint32_t rd(uint64_t reg, unsigned width);
    void wr(uint64_t reg, unsigned width, uint32_t v);
    uint64_t part(svc::Device::Part p) const { return info().region_va[info().device.part[p].region] + info().device.part[p].offset; }
    bool pci_ = false, legacy_ = false, port_ = false;
    uint64_t base_ = 0;                           // MMIO：暫存器；舊版 PCI：第一個 port；新版 PCI：common
};

class Queue {
  public:
    // 在 DMA 記憶體的 at（4 KB 對齊）排一個佇列。最多 want 格；裝置說多少就是多少的（舊版）也收，放不下（room）就失敗
    bool setup(Device& d, uint16_t index, uint32_t at, uint32_t room, uint16_t want);
    uint16_t size() const { return size_; }
    Desc& desc(uint16_t i) { return desc_[i]; }
    void push(uint16_t head);                     // 放進去。都放好才 kick
    void kick();
    bool pop(uint16_t& head, uint32_t& len);      // 裝置做完的。false = 沒有
    bool sane() const { return sane_; }           // 裝置亂寫過
  private:
    Device* d_ = nullptr;
    Desc* desc_ = nullptr;
    volatile uint16_t *avail_ = nullptr, *used_ = nullptr;
    uint16_t size_ = 0, index_ = 0, next_ = 0, seen_ = 0;
    uint64_t notify_ = 0;
    bool sane_ = true;
};

} // namespace virtio
