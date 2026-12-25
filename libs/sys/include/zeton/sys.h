// Zeton — 使用者程式的系統呼叫包裝（約定見 zeton/abi.h）
#pragma once
#include <stdint.h>
#include <zeton/abi.h>

namespace zeton::sys {

using abi::Method, abi::Op, abi::Status, abi::Type;

struct Msg {
    uint64_t tag = 0;
    uint64_t mr[7] = {}; // MR1–MR7；沒用到的也會送出去，所以一律先清成 0
};

// 回傳 D：[7:0] 狀態、[63:32] badge
inline uint64_t raw(Op op, uint32_t cap, Msg& m) {
    uint64_t d = uint64_t(op) | uint64_t(cap) << 32;
#if defined(__x86_64__)
    register uint64_t r10 asm("r10") = m.mr[2];
    register uint64_t r8 asm("r8") = m.mr[3];
    register uint64_t r9 asm("r9") = m.mr[4];
    register uint64_t r12 asm("r12") = m.mr[5];
    register uint64_t r13 asm("r13") = m.mr[6];
    asm volatile("syscall" : "+a"(d), "+D"(m.tag), "+S"(m.mr[0]), "+d"(m.mr[1]), "+r"(r10), "+r"(r8), "+r"(r9), "+r"(r12), "+r"(r13)::"rcx", "r11", "memory");
    m.mr[2] = r10; m.mr[3] = r8; m.mr[4] = r9; m.mr[5] = r12; m.mr[6] = r13;
#elif defined(__aarch64__)
    register uint64_t x8 asm("x8") = d;
    register uint64_t x0 asm("x0") = m.tag;
    register uint64_t x1 asm("x1") = m.mr[0];
    register uint64_t x2 asm("x2") = m.mr[1];
    register uint64_t x3 asm("x3") = m.mr[2];
    register uint64_t x4 asm("x4") = m.mr[3];
    register uint64_t x5 asm("x5") = m.mr[4];
    register uint64_t x6 asm("x6") = m.mr[5];
    register uint64_t x7 asm("x7") = m.mr[6];
    asm volatile("svc #0" : "+r"(x8), "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)::"memory");
    d = x8; m.tag = x0;
    m.mr[0] = x1; m.mr[1] = x2; m.mr[2] = x3; m.mr[3] = x4; m.mr[4] = x5; m.mr[5] = x6; m.mr[6] = x7;
#else
    register uint64_t t0 asm("t0") = d;
    register uint64_t a0 asm("a0") = m.tag;
    register uint64_t a1 asm("a1") = m.mr[0];
    register uint64_t a2 asm("a2") = m.mr[1];
    register uint64_t a3 asm("a3") = m.mr[2];
    register uint64_t a4 asm("a4") = m.mr[3];
    register uint64_t a5 asm("a5") = m.mr[4];
    register uint64_t a6 asm("a6") = m.mr[5];
    register uint64_t a7 asm("a7") = m.mr[6];
    asm volatile("ecall" : "+r"(t0), "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3), "+r"(a4), "+r"(a5), "+r"(a6), "+r"(a7)::"memory");
    d = t0; m.tag = a0;
    m.mr[0] = a1; m.mr[1] = a2; m.mr[2] = a3; m.mr[3] = a4; m.mr[4] = a5; m.mr[5] = a6; m.mr[6] = a7;
#endif
    return d;
}

// 對核心物件呼叫方法；結果在 out（不需要就不給）。工作量太大核心會回 Again，這裡重複呼叫到做完
template <class... A> Status invoke(Msg* out, uint32_t cap, Method method, A... args) {
    static_assert(sizeof...(A) <= 7);
    for (;;) {
        Msg m;
        m.tag = uint64_t(method) << 32 | sizeof...(A);
        int i = 0;
        ((m.mr[i++] = uint64_t(args)), ...);
        auto s = Status(raw(Op::Call, cap, m) & 0xFF);
        if (s == Status::Again) continue;
        if (out) *out = m;
        return s;
    }
}
template <class... A> Status call(uint32_t cap, Method method, A... args) { return invoke(nullptr, cap, method, args...); }

// IPC：訊息在 m（送出去的會被收到的蓋掉）。badge：是誰送來的
inline Status ipc(Op op, uint32_t cap, Msg& m, uint32_t* badge = nullptr) {
    uint64_t d;
    do d = raw(op, cap, m); while (Status(d & 0xFF) == Status::Again);
    if (badge) *badge = uint32_t(d >> 32);
    return Status(d & 0xFF);
}
constexpr uint64_t kTagCap = 8; // 帶一個權能：送出時 MR7 = 自己的格；收到時 MR7 = 放在哪一格

inline void yield() { Msg m; raw(Op::Yield, 0, m); }

// 開發版的主控台：一次送 8 個字。by_line：核心存到換行才一次印完，不會被別人插在中間
inline void print(const char* s, bool by_line = false) {
    while (*s) {
        Msg m;
        if (by_line) m.tag = uint64_t(abi::kLabelLine) << 32;
        for (int i = 0; i < 8 && *s; ++i) m.mr[0] |= uint64_t(uint8_t(*s++)) << (8 * i);
        raw(Op::DebugPutc, 0, m);
    }
}
inline void print_dec(uint64_t v) {
    char b[21];
    int i = 20;
    b[i] = 0;
    do b[--i] = char('0' + v % 10); while (v /= 10);
    print(b + i);
}

inline uint64_t now() { // 頻率在 InitInfo::clock_hz
    uint64_t v;
#if defined(__x86_64__)
    uint32_t l, h;
    asm volatile("rdtsc" : "=a"(l), "=d"(h));
    v = uint64_t(h) << 32 | l;
#elif defined(__aarch64__)
    asm volatile("isb\n mrs %0, cntvct_el0" : "=r"(v));
#else
    asm volatile("rdtime %0" : "=r"(v));
#endif
    return v;
}

} // namespace zeton::sys
