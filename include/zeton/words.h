// Zeton — 命令列用的字：一個 byte 一個 byte 收 UTF-8、一個字幾格寬、打錯時找最像的（階段二 §7）。沒有函式庫，z-shell、z-debugd、z-init 共用
#pragma once
#include <stdint.h>

namespace zeton::words {

// 收 UTF-8。對方可能亂送：太長的寫法、代理字、不成字的都是 kBad
class Utf8 {
    uint32_t code = 0, least = 0;
    uint8_t left = 0;
  public:
    char b[5] = {};                                // 收完的那個字，n 個 byte
    uint8_t n = 0;
    static constexpr uint32_t kMore = 0xFFFFFFFF, kBad = 0xFFFFFFFE;
    void reset() { left = 0; }
    uint32_t take(uint8_t c) {                     // 收完了：字碼；還沒：kMore
        if (left) {
            if ((c & 0xC0) != 0x80) { left = 0; return c < 0x80 ? start(c) : kBad; } // 半個字後面接英文：那半個不要
            b[n++] = char(c);
            code = code << 6 | (c & 0x3F);
            if (--left) return kMore;
            b[n] = 0;
            return code < least || code > 0x10FFFF || (code >= 0xD800 && code < 0xE000) || code < 0xA0 ? kBad : code;
        }
        return start(c);
    }
  private:
    uint32_t start(uint8_t c) {
        b[0] = char(c);
        b[n = 1] = 0;
        if (c < 0x80) return c;
        if (c >= 0xC2 && c < 0xE0) { left = 1; code = c & 0x1F; least = 0x80; }
        else if (c >= 0xE0 && c < 0xF0) { left = 2; code = c & 0x0F; least = 0x800; }
        else if (c >= 0xF0 && c < 0xF5) { left = 3; code = c & 0x07; least = 0x10000; }
        else return kBad;
        return kMore;
    }
};
// 終端機上占幾格：中文、全形 2，附加符號 0
constexpr uint32_t width(uint32_t c) {
    if ((c >= 0x300 && c < 0x370) || (c >= 0x200B && c < 0x2010) || (c >= 0xFE00 && c < 0xFE10)) return 0;
    return (c >= 0x1100 && c < 0x1160) || (c >= 0x2E80 && c < 0xA4D0) || (c >= 0xAC00 && c < 0xD7A4) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFE30 && c < 0xFE70) ||
           (c >= 0xFF00 && c < 0xFF61) || (c >= 0xFFE0 && c < 0xFFE7) || (c >= 0x1F300 && c < 0x1FB00) || (c >= 0x20000 && c < 0x3FFFE) ? 2 : 1;
}
constexpr uint32_t width(const char* s) {
    uint32_t w = 0, code = 0, left = 0;
    for (; *s; ++s) {
        const uint8_t c = uint8_t(*s);
        if (c < 0x80) { ++w; left = 0; }
        else if (c >= 0xC0) { left = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; code = c & (0x3F >> left); }
        else if (left) { code = code << 6 | (c & 0x3F); if (!--left) w += width(code); }
    }
    return w;
}
constexpr uint32_t back(const char* s, uint32_t n) { // 退一個字：前面的 n 個 byte 剩幾個。附加符號和前面的字一起
    while (n) {
        uint32_t code = 0, k = n - 1;
        while (k && (uint8_t(s[k]) & 0xC0) == 0x80) --k;
        const uint8_t c = uint8_t(s[k]);
        code = c < 0x80 ? c : c & (0x7F >> (n - k));
        for (uint32_t i = k + 1; i < n; ++i) code = code << 6 | (uint8_t(s[i]) & 0x3F);
        n = k;
        if (width(code)) break;
    }
    return n;
}

// 差幾個字才一樣：少打、多打、打錯、兩個打反各算一次。大小寫當成一樣
constexpr uint32_t typos(const char* a, const char* b) {
    constexpr uint32_t kMax = 32;
    uint32_t row[3][kMax + 1] = {}, n = 0, m = 0;
    while (a[n]) if (++n > kMax) return 99;
    while (b[m]) if (++m > kMax) return 99;
    auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
    for (uint32_t j = 0; j <= m; ++j) row[0][j] = j;
    for (uint32_t i = 1; i <= n; ++i) {
        auto &now = row[i % 3], &up = row[(i + 2) % 3], &up2 = row[(i + 1) % 3];
        now[0] = i;
        for (uint32_t j = 1; j <= m; ++j) {
            const bool same = low(a[i - 1]) == low(b[j - 1]);
            uint32_t v = up[j - 1] + !same;
            if (up[j] + 1 < v) v = up[j] + 1;
            if (now[j - 1] + 1 < v) v = now[j - 1] + 1;
            if (i > 1 && j > 1 && low(a[i - 1]) == low(b[j - 2]) && low(a[i - 2]) == low(b[j - 1]) && up2[j - 2] + 1 < v) v = up2[j - 2] + 1;
            now[j] = v;
        }
    }
    return row[n % 3][m];
}
// 最像的那一個，由呼叫的人一個一個給：Closest c(打的); c.look("restart"); … c.best
struct Closest {
    const char *typed, *best = nullptr;
    uint32_t score = 99;
    constexpr explicit Closest(const char* t) : typed(t) {}
    constexpr void look(const char* name) {
        uint32_t n = 0, m = 0;
        while (typed[n]) ++n;
        while (name[m]) ++m;
        if (!n) return;
        uint32_t d = typos(typed, name);
        const uint32_t allow = n <= 2 ? 1 : n <= 4 ? 1 : 2;  // 很短的錯兩個字就是別的字了
        if (d > allow || d >= (n > m ? n : m)) d = 99;
        bool head = n >= 2 && n < m, tail = n >= 2;           // 只打了前面一段；服務名稱少打 z-
        for (uint32_t i = 0; i < n && head; ++i) head = typed[i] == name[i];
        if (m != n + 2 || name[0] != 'z' || name[1] != '-') tail = false;
        for (uint32_t i = 0; i < n && tail; ++i) tail = typed[i] == name[i + 2];
        if (tail) d = 0;
        else if (head && d > 1) d = 1;
        if (d < score) { score = d; best = name; }
    }
};

static_assert(typos("resart", "restart") == 1 && typos("sned", "send") == 1 && typos("PS", "ps") == 0 && width("服務 a") == 6 && back("a中", 4) == 1);
} // namespace zeton::words
