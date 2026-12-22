// Zeton UEFI Loader — freestanding 執行期：編譯器可能自動產生 memset/memcpy/memmove 呼叫
// （主機端測試 test/host 不編這個檔，用系統的 libc）
#include <stddef.h>
#include <stdint.h>

extern "C" void* memset(void* d, int c, size_t n) {
    auto* p = static_cast<uint8_t*>(d);
    while (n--) *p++ = uint8_t(c);
    return d;
}
extern "C" void* memcpy(void* d, const void* s, size_t n) {
    auto* a = static_cast<uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    while (n--) *a++ = *b++;
    return d;
}
extern "C" void* memmove(void* d, const void* s, size_t n) {
    auto* a = static_cast<uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    if (a < b)
        while (n--) *a++ = *b++;
    else
        while (n--) a[n] = b[n];
    return d;
}
