// Zeton UEFI Loader — 日誌輸出
#include "loader.h"

namespace loader {

namespace {
EFI_SYSTEM_TABLE* gST = nullptr;
EFI_SERIAL_IO_PROTOCOL* gSerial = nullptr;
bool gConOut = true;
bool gExited = false;
char gLast[200];
LogBox* gBox = nullptr;
char gEarly[4096]; // logbox 準備好以前的
size_t gEarlyN = 0;

void keep(const char* s, size_t n) {
    if (gBox) return logbox_write(gBox, s, n);
    for (size_t i = 0; i < n && gEarlyN < sizeof gEarly; ++i) gEarly[gEarlyN++] = s[i];
}

void conout(const char* s) {
    CHAR16 buf[96];
    int n = 0;
    auto flush = [&] {
        buf[n] = 0;
        gST->ConOut->OutputString(gST->ConOut, buf);
        n = 0;
    };
    for (; *s; ++s) {
        if (*s == '\n') {
            buf[n++] = u'\r';
        }
        buf[n++] = CHAR16(uint8_t(*s));
        if (n >= 90) flush();
    }
    if (n) flush();
}

void serial(const char* s, UINTN len) {
    while (len) {
        UINTN n = len;
        if (EFI_ERROR(gSerial->Write(gSerial, &n, s)) || n == 0) return;
        s += n;
        len -= n;
    }
}
} // namespace

void log_init(EFI_SYSTEM_TABLE* st) {
    gST = st;
    void* p = nullptr;
    if (!EFI_ERROR(st->BootServices->LocateProtocol(&kSerialIoGuid, nullptr, &p))) gSerial = static_cast<EFI_SERIAL_IO_PROTOCOL*>(p);
}

void log_use_conout(bool on) { gConOut = on; }
void log_boot_services_exited() { gExited = true; }
void log_attach(LogBox* box) {
    gBox = box;
    logbox_write(box, gEarly, gEarlyN);
}
const char* log_last() { return gLast; }

Line& Line::c(char ch) {
    if (n_ < int(sizeof(buf_)) - 1) buf_[n_++] = ch;
    return *this;
}

Line& Line::s(const char* a) {
    while (a && *a) c(*a++);
    return *this;
}

Line& Line::w(const CHAR16* t) {
    while (t && *t) {
        CHAR16 ch = *t++;
        c(ch >= 0x20 && ch < 0x7F ? char(ch) : '?');
    }
    return *this;
}

Line& Line::hex(uint64_t v) {
    s("0x");
    int digits = 1;
    while (digits < 16 && (v >> (digits * 4))) ++digits;
    if (digits < 8) digits = 8;
    for (int i = digits - 1; i >= 0; --i) {
        uint8_t d = (v >> (i * 4)) & 0xF;
        c(char(d < 10 ? '0' + d : 'A' + d - 10));
    }
    return *this;
}

Line& Line::dec(uint64_t v) {
    char t[21];
    int i = 0;
    do { t[i++] = char('0' + v % 10); v /= 10; } while (v);
    while (i) c(t[--i]);
    return *this;
}

Line& Line::bytes(uint64_t n) {
    if (n < 10 * 1024) return dec(n).s(" bytes");
    if (n < 10 * 1024 * 1024) return dec(n / 1024).s(" KiB");
    uint64_t tenths = n * 10 / (1024 * 1024);
    return dec(tenths / 10).c('.').dec(tenths % 10).s(" MiB");
}

void Line::end() {
    buf_[n_] = 0;
    for (int i = 0; i <= n_; ++i) gLast[i] = buf_[i];
    if (!gExited) {
        // 文字模式時 ConOut 在 OVMF／AAVMF 上本來就同時送到序列埠；只有關掉 ConOut（圖形畫面）時才直接寫序列埠
        if (gSerial && !gConOut) {
            serial(buf_, UINTN(n_));
            serial("\r\n", 2);
        }
        if (gConOut && gST) {
            conout(buf_);
            conout("\n");
        }
    }
    keep(buf_, size_t(n_));
    keep("\n", 1);
    splash::log_line(buf_);
    n_ = 0;
}

} // namespace loader
