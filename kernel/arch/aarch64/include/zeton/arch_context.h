// aarch64 的暫存器現場（順序和 entry.S 的 zeton_vector_common 相同）
#pragma once
#include <stdint.h>
extern "C" void zeton_guard_fail();
namespace zeton::arch {
struct alignas(16) Context {
    uint64_t x[31];
    uint64_t sp, elr, spsr; // sp = SP_EL0（bdm 和使用者程式都用它；SP_EL1 只給例外處理）
};
struct JumpBuf { uint64_t r[13]; }; // x19–x30 sp
inline uint64_t ctx_pc(const Context& c) { return c.elr; }
inline void ctx_set_pc(Context& c, uint64_t pc) { c.elr = pc; }
inline bool ctx_irqs_on(const Context& c) { return !(c.spsr & 1 << 7); }
inline void ctx_unwind(Context& c, JumpBuf* jb) {
    c.elr = reinterpret_cast<uint64_t>(&zeton_guard_fail);
    c.x[0] = reinterpret_cast<uint64_t>(jb);
}
inline bool ctx_is_user(const Context& c) { return (c.spsr & 0xF) == 0 && c.elr; } // EL0t；全 0 = 還沒設定過
inline uint64_t ctx_sp(const Context& c) { return c.sp; }
inline void ctx_init_user(Context& c, uint64_t pc, uint64_t sp, uint64_t arg) {
    c = Context{};
    c.elr = pc;
    c.sp = sp;
    c.x[0] = arg;
}
// 除錯用的編號：x0–x30 sp pc cpsr
constexpr int kRegs = 34, kRegPc = 32;
inline uint64_t ctx_reg(const Context& c, int i) { return i < 31 ? c.x[i] : i == 31 ? c.sp : i == 32 ? c.elr : c.spsr; }
inline void ctx_set_reg(Context& c, int i, uint64_t v) {
    constexpr uint64_t kFlags = 0xF0000000; // N Z C V
    (i < 31 ? c.x[i] : i == 31 ? c.sp : i == 32 ? c.elr : c.spsr) = i == 33 ? (c.spsr & ~kFlags) | (v & kFlags) : v;
}
inline bool ctx_step(Context& c, bool on) { c.spsr = on ? c.spsr | 1 << 21 : c.spsr & ~(1ull << 21); return true; } // SS；還要 MDSCR_EL1.SS（step_mode）
// 系統呼叫的暫存器（zeton/abi.h）
inline uint64_t& ctx_d(Context& c) { return c.x[8]; }
inline uint64_t& ctx_mr(Context& c, int i) { return c.x[i]; }
} // namespace zeton::arch
