// SHA-256（FIPS 180-4）。只有整塊算一次的用法，不配置記憶體
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace zeton {
struct Sha256 { uint8_t b[32]; };
constexpr bool operator==(const Sha256& a, const Sha256& c) { for (int i = 0; i < 32; ++i) if (a.b[i] != c.b[i]) return false; return true; }

struct Sha256Quiet { constexpr void operator()() const {} };
template <class F = Sha256Quiet> constexpr Sha256 sha256(const uint8_t* p, size_t n, F each = {}) { // each：每 4 KB 叫一次（檔案大時要報平安）
    constexpr uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    auto block = [&](const uint8_t* q) {
        auto r = [](uint32_t x, int s) { return x >> s | x << (32 - s); };
        uint32_t w[64] = {};
        for (int i = 0; i < 16; ++i) w[i] = uint32_t(q[i * 4]) << 24 | uint32_t(q[i * 4 + 1]) << 16 | uint32_t(q[i * 4 + 2]) << 8 | q[i * 4 + 3];
        for (int i = 16; i < 64; ++i) w[i] = w[i - 16] + (r(w[i - 15], 7) ^ r(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (r(w[i - 2], 17) ^ r(w[i - 2], 19) ^ w[i - 2] >> 10);
        uint32_t v[8] = {};
        for (int i = 0; i < 8; ++i) v[i] = h[i];
        for (int i = 0; i < 64; ++i) {
            const uint32_t a = v[7] + (r(v[4], 6) ^ r(v[4], 11) ^ r(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            const uint32_t b = (r(v[0], 2) ^ r(v[0], 13) ^ r(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            for (int j = 7; j; --j) v[j] = v[j - 1];
            v[4] += a;
            v[0] = a + b;
        }
        for (int i = 0; i < 8; ++i) h[i] += v[i];
    };
    size_t left = n;
    for (; left >= 64; left -= 64, p += 64) { if (left % 4096 < 64) each(); block(p); }
    uint8_t end[128] = {};
    for (size_t i = 0; i < left; ++i) end[i] = p[i];
    end[left] = 0x80;
    const size_t size = left < 56 ? 64 : 128;
    for (int i = 0; i < 8; ++i) end[size - 1 - size_t(i)] = uint8_t(uint64_t(n) * 8 >> (8 * i));
    block(end);
    if (size == 128) block(end + 64);
    Sha256 out{};
    for (int i = 0; i < 32; ++i) out.b[i] = uint8_t(h[i / 4] >> (24 - 8 * (i % 4)));
    return out;
}
namespace sha256_test {
constexpr uint8_t abc[3] = {'a', 'b', 'c'};
static_assert(sha256(abc, 3).b[0] == 0xba && sha256(abc, 3).b[1] == 0x78 && sha256(abc, 3).b[31] == 0xad); // FIPS 180-4 的例子
static_assert(sha256(abc, 0).b[0] == 0xe3 && sha256(abc, 0).b[31] == 0x55);
}
} // namespace zeton
