// z-debugd 的工具：序列埠。核心已經設定好鮑率、中斷
#include "debugd.h"

static uint32_t port_in(int r) { sys::Msg m; return sys::invoke(&m, svc::kSlotConsole, abi::Method::PortIn, dir().console_base + unsigned(r), 1) == abi::Status::Ok ? uint32_t(m.mr[0]) : 0x20; }
template <class T> static volatile T& reg(int off) { return *reinterpret_cast<volatile T*>(svc::kConsoleVa + dir().console_base + unsigned(off)); }

void tx_ready() {
    switch (ConsoleKind(dir().console_kind)) {
    case ConsoleKind::Pc16550: while (!(port_in(5) & 0x20)) {} break;
    case ConsoleKind::Mmio16550: while (!(reg<uint8_t>(5) & 0x20)) {} break;
    case ConsoleKind::Pl011: while (reg<uint32_t>(0x18) & 1u << 5) {} break;
    default: break;
    }
}
void tx(char c) {
    tx_ready();
    switch (ConsoleKind(dir().console_kind)) {
    case ConsoleKind::Pc16550: sys::call(svc::kSlotConsole, abi::Method::PortOut, dir().console_base, 1, uint8_t(c)); break;
    case ConsoleKind::Mmio16550: reg<uint8_t>(0) = uint8_t(c); break;
    case ConsoleKind::Pl011: reg<uint32_t>(0) = uint8_t(c); break;
    default: break;
    }
}
int rx() {
    switch (ConsoleKind(dir().console_kind)) {
    case ConsoleKind::Pc16550: return port_in(5) & 1 ? int(port_in(0) & 0xFF) : -1;
    case ConsoleKind::Mmio16550: return reg<uint8_t>(5) & 1 ? int(reg<uint8_t>(0)) : -1;
    case ConsoleKind::Pl011:
        if (reg<uint32_t>(0x18) & 1u << 4) { reg<uint32_t>(0x44) = 1u << 4 | 1u << 6; return -1; } // 收乾淨了：放掉中斷
        return int(reg<uint32_t>(0) & 0xFF);
    default: return -1;
    }
}
