// Zeton libs/scxml — 線性配置器（freestanding，不釋放；整份狀態圖的生命週期相同）
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace zeton::scxml {

struct Arena {
    uint8_t* base = nullptr;
    size_t capacity = 0;
    size_t used = 0;

    void* alloc(size_t n, size_t align = 8) {
        size_t p = (used + align - 1) & ~(align - 1);
        if (p + n > capacity) return nullptr;
        used = p + n;
        uint8_t* r = base + p;
        for (size_t i = 0; i < n; ++i) r[i] = 0;
        return r;
    }

    template <typename T>
    T* make() { return static_cast<T*>(alloc(sizeof(T), alignof(T))); } // 僅限 trivial 型別

    char* copy(const char* s, size_t n) {
        char* d = static_cast<char*>(alloc(n + 1, 1));
        if (!d) return nullptr;
        for (size_t i = 0; i < n; ++i) d[i] = s[i];
        d[n] = 0;
        return d;
    }
};

} // namespace zeton::scxml
