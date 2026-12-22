// Zeton — freestanding C++ 執行期最小支援
#include <stddef.h>
#include <stdint.h>
#include <zeton/arch.h>
#include <zeton/klog.h>

extern "C" {

void* memset(void* d, int c, size_t n) {
    auto* p = static_cast<uint8_t*>(d);
    while (n--) *p++ = uint8_t(c);
    return d;
}

void* memcpy(void* d, const void* s, size_t n) {
    auto* a = static_cast<uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    while (n--) *a++ = *b++;
    return d;
}

void* memmove(void* d, const void* s, size_t n) {
    auto* a = static_cast<uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    if (a < b) while (n--) *a++ = *b++;
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}

int memcmp(const void* x, const void* y, size_t n) {
    auto* a = static_cast<const uint8_t*>(x);
    auto* b = static_cast<const uint8_t*>(y);
    for (; n; --n, ++a, ++b)
        if (*a != *b) return *a - *b;
    return 0;
}

void __cxa_pure_virtual() {
    zeton::klog::line("panic", "pure virtual call");
    zeton::arch::halt_forever();
}

int __cxa_atexit(void (*)(void*), void*, void*) { return 0; } // kernel 不會結束
void* __dso_handle = nullptr;

} // extern "C"
