#include <zeton/arch.h>
#include <zeton/klog.h>

namespace zeton::klog {

void puts(const char* s) {
    while (*s) arch::early_console_putc(*s++);
}

void hex(uint64_t v) {
    puts("0x");
    for (int i = 15; i >= 0; --i) {
        uint8_t n = (v >> (i * 4)) & 0xF;
        arch::early_console_putc(char(n < 10 ? '0' + n : 'A' + n - 10));
    }
}

void dec(uint64_t v) {
    char buf[21];
    int i = 20;
    buf[i] = 0;
    do { buf[--i] = char('0' + v % 10); v /= 10; } while (v && i > 0);
    puts(&buf[i]);
}

void line(const char* tag, const char* msg) {
    puts("[");
    puts(tag);
    puts("] ");
    puts(msg);
    puts("\n");
}

void reg(int i, const char* name, uint64_t v) {
    if (i && i % 3 == 0) puts("\n");
    int n = 0;
    while (name[n]) ++n;
    for (; n < 5; ++n) puts(" ");
    puts(name);
    puts("=");
    hex(v);
}

} // namespace zeton::klog
