// x86_64 的暫存器現場（順序和 entry.S 的 isr_common 相同）
#pragma once
#include <stdint.h>
extern "C" void zeton_guard_fail();
namespace zeton::arch {
struct alignas(16) Context {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error;
    uint64_t rip, cs, rflags, rsp, ss; // CPU 自己存的
};
struct JumpBuf { uint64_t r[7]; }; // rbx rbp r12–r15 rsp
inline uint64_t ctx_pc(const Context& c) { return c.rip; }
inline void ctx_set_pc(Context& c, uint64_t pc) { c.rip = pc; }
inline bool ctx_irqs_on(const Context& c) { return c.rflags & 1 << 9; }
inline void ctx_unwind(Context& c, JumpBuf* jb) {
    c.rip = reinterpret_cast<uint64_t>(&zeton_guard_fail);
    c.rdi = reinterpret_cast<uint64_t>(jb);
    c.rflags = 0x202; // 只留 IF（DF、AC 這些可能被弄亂的都清掉）
}
inline bool ctx_is_user(const Context& c) { return (c.cs & 3) == 3; }
inline uint64_t ctx_sp(const Context& c) { return c.rsp; }
inline void ctx_init_user(Context& c, uint64_t pc, uint64_t sp, uint64_t arg) {
    c = Context{};
    c.rip = pc;
    c.rsp = sp;
    c.rdi = arg;
    c.cs = 0x33;
    c.ss = 0x2B;
    c.rflags = 0x202; // IF
}
// 系統呼叫的暫存器（zeton/abi.h）
inline uint64_t& ctx_d(Context& c) { return c.rax; }
inline uint64_t& ctx_mr(Context& c, int i) {
    uint64_t* const r[8] = {&c.rdi, &c.rsi, &c.rdx, &c.r10, &c.r8, &c.r9, &c.r12, &c.r13};
    return *r[i];
}
} // namespace zeton::arch
