#pragma once
#include <stdint.h>
// Zeton — x86 的 PCID（位址空間編號）。只算該寫什麼，不碰硬體，主機端測試用同一份（kernel/test/host/object_test.cpp）
//
// 開了 PCID，換 CR3 不必清 TLB：項目帶著編號，bit 63 = 1 表示「留著這個編號的項目」。
// 沒在用的位址空間改了頁表時，INVLPG 清不到它（INVPCID 可以，但不是每顆 CPU 都有），所以先記下來，下次換到它時整個清掉。
// 這些狀態只是「哪些還沒清」：換核心時全部清一次 TLB 就能從零開始，不用交接。

namespace zeton::arch {

struct Pcid {
    static constexpr uint64_t kKeep = 1ull << 63;
    bool on = false;
    uint64_t stale[1024 / 64] = {};

    // 換到這個位址空間要寫進 CR3 的值
    uint64_t cr3(uint64_t root, uint32_t id) {
        if (!on) return root; // 沒有 PCID：換 CR3 就會清掉所有非 Global 的項目
        uint64_t& w = stale[id / 64];
        const uint64_t bit = 1ull << (id % 64), keep = w & bit ? 0 : kKeep;
        w &= ~bit;
        return root | id | keep;
    }
    // 這個編號有項目要清、而它沒在用
    void defer(uint32_t id) { stale[id / 64] |= 1ull << (id % 64); }
};

} // namespace zeton::arch
