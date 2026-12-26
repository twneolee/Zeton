// z-inputd 的硬體：PS/2 鍵盤，i8042（x86；階段二 §8.6）。兩個 port 和 IRQ 1 是 z-init 給的（<need ps2="1"/>）
//
// 控制器把按鍵換成第一套編號（translate），和 Linux 的按鍵編號幾乎一樣，只有 E0 開頭的要另外查。
// 筆電內建的鍵盤多半在這裡。沒有的機器讀到 0xFF，或怎麼問都不回答。
#include "source.h"

bool ps2_source::port(uint32_t slot, uint32_t number, uint8_t& v) {
    sys::Msg m;
    if (sys::invoke(&m, slot, abi::Method::PortIn, number, 1) != abi::Status::Ok) return false;
    v = uint8_t(m.mr[0]);
    return true;
}
uint8_t ps2_source::status() { uint8_t v; return port(svc::kSlotPs2Command, 0x64, v) ? v : 0xFF; }
uint8_t ps2_source::data() { uint8_t v; return port(svc::kSlotPs2Data, 0x60, v) ? v : 0xFF; }
bool ps2_source::tell(uint8_t to, uint8_t v) { // to：0x60 給鍵盤（或接在命令後面）、0x64 給控制器
    for (const uint64_t t0 = sys::now(); status() & 2; sys::yield()) if (sys::now() - t0 > ms(20)) return false;
    return sys::call(to == 0x64 ? svc::kSlotPs2Command : svc::kSlotPs2Data, abi::Method::PortOut, to, 1, v) == abi::Status::Ok;
}
int ps2_source::answer(uint64_t limit) { // -1 = 沒有回答
    for (const uint64_t t0 = sys::now();; sys::yield()) {
        if (const uint8_t s = status(); s != 0xFF && s & 1) return data();
        if (sys::now() - t0 >= limit) return -1;
    }
}
void ps2_source::flush() { for (int i = 0; i < 64 && status() != 0xFF && status() & 1; ++i) data(); }

source::Step ps2_source::probe() {
    switch (stage) {
    case 0: {
        if (status() == 0xFF) return Step::Absent;
        if (!tell(0x64, 0xAD) || !tell(0x64, 0xA7)) return Step::Absent; // 先關掉鍵盤和滑鼠，問控制器的時候才不會混在一起
        flush();
        if (!tell(0x64, 0x20)) return Step::Absent;
        const int was = answer(ms(50));
        if (was < 0) return Step::Absent;
        // 鍵盤要中斷、要換編號；滑鼠不要
        if (!tell(0x64, 0x60) || !tell(0x60, uint8_t((was | 0x01 | 0x20 | 0x40) & ~(0x02 | 0x10))) || !tell(0x64, 0xAE)) return Step::Failed;
        stage = 1;
        [[fallthrough]];
    }
    case 1: // 重設鍵盤：先回 FA，自我檢查完再回 AA
        flush();
        if (!tell(0x60, 0xFF)) return Step::Failed;
        since = sys::now();
        stage = 2;
        return Step::More;
    case 2:
    case 3: {
        const int a = answer(0);
        if (a == 0xFA) { stage = 3; return Step::More; }
        if (a == 0xAA && stage == 3) { stage = 4; return Step::More; }
        if (a == 0xFE || a == 0xFC) { if (++tries >= 3) return Step::Failed; stage = 1; return Step::More; }
        if (sys::now() - since < ms(stage == 2 ? 500 : 2000)) return Step::More;
        return stage == 2 ? Step::Absent : Step::Failed; // 連 FA 都沒有：沒接鍵盤
    }
    default: // 開始送按鍵
        if (!tell(0x60, 0xF4) || answer(ms(50)) != 0xFA) return Step::Failed;
        prefix = skip = 0;
        heard();
        return Step::Done;
    }
}
bool ps2_source::read(Key& k) {
    for (int i = 0; i < 64; ++i) {
        const uint8_t s = status();
        if (s == 0xFF || !(s & 1)) return false;
        const uint8_t v = data();
        if (s & 0x20) continue; // 滑鼠的
        if (skip) { --skip; continue; }
        if (v == 0xE1) { skip = 2; continue; } // Pause：E1 1D 45（放開也是一串），不用
        if (v == 0xE0) { prefix = v; continue; }
        const bool more = prefix;
        prefix = 0;
        if (v == 0 || v == 0xFF) { garbled = true; return false; } // 漏了按鍵：不知道哪些還按著，重來
        uint16_t code = v & 0x7F;
        if (more) {
            static constexpr uint8_t map[][2] = {{0x1C, 96}, {0x1D, 97}, {0x35, 98}, {0x38, 100}, {0x47, 102}, {0x48, 103}, {0x49, 104}, {0x4B, 105}, {0x4D, 106}, {0x4F, 107}, {0x50, 108}, {0x51, 109}, {0x52, 110}, {0x53, 111}};
            uint16_t to = 0;
            for (const auto& m : map) if (m[0] == code) to = m[1];
            if (!(code = to)) continue; // 假的 shift、多媒體鍵
        } else if (code > 0x58) continue;
        k = {code, !(v & 0x80)};
        return true;
    }
    return false;
}
