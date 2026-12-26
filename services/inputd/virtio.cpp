// z-inputd 的硬體：virtio 輸入裝置（階段二 §8.6）。z-init 給一個同種類的；給的是滑鼠就當作沒有鍵盤
#include "source.h"

namespace {
constexpr uint32_t kQueueRoom = 32 << 10, kEvents = 32 << 10; // DMA 記憶體怎麼分
constexpr uint8_t kSelectBits = 0x11, kEvKey = 1;
constexpr uint32_t kKeyA = 30, kKeyEnter = 28;
struct Event { volatile uint16_t type, code; volatile uint32_t value; };
Event& event(uint32_t i) { return virtio::Device::memory<Event>(kEvents)[i]; }
} // namespace

source::Step virtio_source::probe() {
    uint64_t got;
    if (!device.open()) return Step::Absent;
    if (!device.reset(ms(100)) || !device.negotiate(0, got)) return Step::Failed;
    device.config8(0, kSelectBits); // 有哪些鍵
    device.config8(1, kEvKey);
    auto has = [&](uint32_t key) { return key / 8 < device.config8(2) && device.config8(8 + key / 8) >> (key % 8) & 1; };
    if (!has(kKeyA) || !has(kKeyEnter)) return device.reset(ms(100)), Step::Absent;
    if (!queue.setup(device, 0, 0, kQueueRoom, 64)) return Step::Failed;
    for (uint16_t i = 0; i < queue.size(); ++i) {
        queue.desc(i) = {device.phys(kEvents + i * uint32_t(sizeof(Event))), sizeof(Event), virtio::kWrite, 0};
        queue.push(i);
    }
    if (!device.ready()) return Step::Failed;
    queue.kick();
    return Step::Done;
}
bool virtio_source::read(Key& k) {
    uint16_t i;
    uint32_t len;
    while (queue.pop(i, len)) {
        const uint16_t type = event(i).type, code = event(i).code;
        const uint32_t value = event(i).value;
        queue.push(i);
        queue.kick();
        if (type != kEvKey || len < sizeof(Event) || value > 1) continue; // 2 = 它自己說的重複
        k = {code, value == 1};
        return true;
    }
    return false;
}
void virtio_source::heard() {
    const auto irq = device.info().irq;
    if (irq == svc::IrqKind::Line) device.interrupt();
    if (irq != svc::IrqKind::Poll) sys::call(svc::kSlotIrq, abi::Method::IrqAck);
}
