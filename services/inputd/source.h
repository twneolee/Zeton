// z-inputd 的檔案共用的（設計：階段二 §8.6）
//   inputd.cpp  class inputd  主圖 z-inputd.scxml：有沒有鍵盤可以用；把按鍵變成字
//   keys.cpp    class keys    z-keys.scxml：一個鍵盤，每個一份
//   virtio.cpp、ps2.cpp       硬體。只當工具：不送 event，keys 照它的回答決定
#pragma once
#include "../../libs/virtio/virtio.h"
#include <stdint.h>
#include <zeton/service.h>
#include <zeton/service_abi.h>
#include <zeton/sys.h>

using namespace zeton;

struct Key { uint16_t code; bool down; }; // code：Linux 的按鍵編號（virtio 直接給；PS/2 換過來）
constexpr uint16_t kMaxCode = 256;

class source {
  public:
    enum class Step : uint8_t { More, Done, Absent, Failed }; // More：還沒好，10 ms 後再叫
    virtual void begin() {}                  // 開始重設、認鍵盤
    virtual Step probe() { return Step::Absent; }
    virtual bool read(Key&) { return false; } // 下一個按鍵；false = 沒有了
    virtual bool broken() { return false; }
    virtual bool stop() { return true; }     // false = 停不下來
    virtual bool polled() { return false; }  // 沒有中斷，要一直看
    virtual void heard() {}                  // 讀完了：可以再通知
    static uint64_t ms(uint64_t n) { return zt::clock_hz() / 1000 * n; }
};

class virtio_source : public source {
    virtio::Device device;
    virtio::Queue queue;
  public:
    Step probe() override;
    bool read(Key& k) override;
    bool broken() override { return !queue.sane() || device.broken(); }
    bool stop() override { return device.reset(ms(100)); }
    bool polled() override { return device.info().irq == svc::IrqKind::Poll; }
    void heard() override;
};

class ps2_source : public source { // i8042。韌體可能用 USB 鍵盤假裝成它
    uint8_t stage = 0, tries = 0, prefix = 0, skip = 0;
    uint64_t since = 0;
    bool garbled = false;
    static bool port(uint32_t slot, uint32_t number, uint8_t& v);
    static uint8_t status();
    static uint8_t data();
    static bool tell(uint8_t port, uint8_t v);
    static int answer(uint64_t limit);
    static void flush();
  public:
    void begin() override { stage = tries = prefix = skip = 0; garbled = false; }
    Step probe() override;
    bool read(Key& k) override;
    bool broken() override { return garbled || status() == 0xFF; }
    bool stop() override { return true; }
    void heard() override { sys::call(svc::kSlotPs2Irq, abi::Method::IrqAck); }
};

class keys {                                 // 一個鍵盤
    source* from = nullptr;
    const char* what = "";
    uint8_t held[kMaxCode / 8] = {};         // 現在按著的
    uint64_t resets[3] = {};
    enum class Phase : uint8_t { Off, Probing, Ready } phase = Phase::Off;
    void release();
  public:
    int me = -1;                             // 我是第幾份圖
    bool open(source& s, const char* name);
    void tick();
    uint32_t pace() const { return phase == Phase::Probing || (phase == Phase::Ready && from->polled()) ? 10 : 1000; }
    bool pressed(uint16_t code) const { return held[code / 8] >> (code % 8) & 1; }
    bool usable() const { return zt::in(me, "ready"); }
    bool settled() const { return zt::in(me, "absent") || zt::in(me, "broken"); } // 沒有，或不會好了

    ZT_ENTER(keys, probing) { phase = Phase::Probing; from->begin(); }
    ZT_ENTER(keys, ready) { phase = Phase::Ready; }
    ZT_EXIT(keys, ready) { phase = Phase::Off; release(); }
    ZT_ENTER(keys, resetting);
    ZT_ENTER(keys, broken);
    ZT_ENTER(keys, absent) { phase = Phase::Off; release(); }
};

void on_key(uint16_t code, bool down);       // inputd.cpp
