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
// 除錯用的編號：rax rbx rcx rdx rsi rdi rbp rsp r8–r15 rip eflags
constexpr int kRegs = 18, kRegPc = 16;
inline uint64_t ctx_reg(const Context& c, int i) {
    const uint64_t r[kRegs] = {c.rax, c.rbx, c.rcx, c.rdx, c.rsi, c.rdi, c.rbp, c.rsp, c.r8, c.r9, c.r10, c.r11, c.r12, c.r13, c.r14, c.r15, c.rip, c.rflags};
    return r[i];
}
inline void ctx_set_reg(Context& c, int i, uint64_t v) {
    uint64_t* const r[kRegs] = {&c.rax, &c.rbx, &c.rcx, &c.rdx, &c.rsi, &c.rdi, &c.rbp, &c.rsp, &c.r8, &c.r9, &c.r10, &c.r11, &c.r12, &c.r13, &c.r14, &c.r15, &c.rip, &c.rflags};
    constexpr uint64_t kFlags = 0xCD5; // CF PF AF ZF SF DF OF；TF 由 SetStep 管，IF、IOPL 這些不准動
    *r[i] = i == kRegs - 1 ? (c.rflags & ~kFlags) | (v & kFlags) : v;
}
inline bool ctx_step(Context& c, bool on) { c.rflags = on ? c.rflags | 1 << 8 : c.rflags & ~(1ull << 8); return true; } // TF
// 系統呼叫的暫存器（zeton/abi.h）
inline uint64_t& ctx_d(Context& c) { return c.rax; }
inline uint64_t& ctx_mr(Context& c, int i) {
    uint64_t* const r[8] = {&c.rdi, &c.rsi, &c.rdx, &c.r10, &c.r8, &c.r9, &c.r12, &c.r13};
    return *r[i];
}
} // namespace zeton::arch
