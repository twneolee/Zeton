// x86_64 的暫存器現場（順序和 entry.S 的 isr_common 相同）
#pragma once
#include <stdint.h>
extern "C" void zeton_guard_fail();
namespace zeton::arch {
struct Context {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error;
    uint64_t rip, cs, rflags, rsp, ss; // CPU 自己存的
};
struct JumpBuf { uint64_t r[7]; }; // rbx rbp r12–r15 rsp
inline uint64_t ctx_pc(const Context& c) { return c.rip; }
inline bool ctx_irqs_on(const Context& c) { return c.rflags & 1 << 9; }
inline void ctx_unwind(Context& c, JumpBuf* jb) {
    c.rip = reinterpret_cast<uint64_t>(&zeton_guard_fail);
    c.rdi = reinterpret_cast<uint64_t>(jb);
    c.rflags = 0x202; // 只留 IF（DF、AC 這些可能被弄亂的都清掉）
}
} // namespace zeton::arch
