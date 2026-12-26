// z-keys — class keys：z-keys.scxml，一個鍵盤（virtio、PS/2；P13 起每個 USB 鍵盤）
//
// 按鍵不經過圖。同一個鍵一直說「按下」（PS/2 按住時會）只算一次：重複由 inputd 自己數，每種鍵盤才會一樣。
#include "source.h"

ZT_CHART("z-keys.scxml")

bool keys::open(source& s, const char* name) {
    from = &s;
    what = name;
    me = zt::open("z-keys.scxml", this);
    return me >= 0;
}
void keys::tick() {
    if (phase == Phase::Probing) {
        const auto r = from->probe();
        if (r == source::Step::More) return;
        phase = Phase::Off;
        return zt::post_to(me, r == source::Step::Done ? "done" : r == source::Step::Absent ? "error.absent" : "error.device");
    }
    if (phase != Phase::Ready) return;
    for (int twice = 0; twice < 2; ++twice) { // 讀完才放開中斷，放開以後再看一次：遮著的時候才來的不會漏
        Key k;
        for (int n = 0; n < 256 && from->read(k); ++n) {
            if (k.code >= kMaxCode || pressed(k.code) == k.down) continue;
            held[k.code / 8] ^= uint8_t(1u << (k.code % 8));
            on_key(k.code, k.down);
        }
        if (!twice) from->heard();
    }
    if (from->broken()) zt::post_to(me, "device.error");
}
void keys::release() { // 鍵盤不在了，不會再說「放開」：替它說
    for (uint32_t c = 0; c < kMaxCode; ++c) {
        if (!pressed(uint16_t(c))) continue;
        held[c / 8] ^= uint8_t(1u << (c % 8));
        on_key(uint16_t(c), false);
    }
}
void keys::resetting() {
    release();
    const uint64_t t = sys::now();
    const bool often = resets[0] && t - resets[0] < source::ms(30000); // 這次以外，30 秒內已經有 3 次
    resets[0] = resets[1]; resets[1] = resets[2]; resets[2] = t;
    if (often) return zt::post("limit");
    zt::post(from->stop() ? "done" : "error.device");
}
void keys::broken() {
    phase = Phase::Off;
    from->stop(); // 停得下來就停：它不再搶別的鍵盤的字
    char line[64] = {};
    uint32_t n = 0;
    for (const char* s : (const char* const[]){"the ", what, " keyboard is given up"}) while (*s) line[n++] = *s++;
    zt::log(line);
}
