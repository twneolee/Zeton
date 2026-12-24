// riscv64 的暫存器現場（順序和 entry.S 的 zeton_trap 相同）
#pragma once
#include <stdint.h>
extern "C" void zeton_guard_fail();
namespace zeton::arch {
struct alignas(16) Context {
    uint64_t x[32]; // x[0] 不用
    uint64_t pc, sstatus;
};
struct JumpBuf { uint64_t r[14]; }; // ra sp s0–s11
inline uint64_t ctx_pc(const Context& c) { return c.pc; }
inline void ctx_set_pc(Context& c, uint64_t pc) { c.pc = pc; }
inline bool ctx_irqs_on(const Context& c) { return c.sstatus & 1 << 5; } // SPIE = 進來以前的 SIE
inline void ctx_unwind(Context& c, JumpBuf* jb) {
    c.pc = reinterpret_cast<uint64_t>(&zeton_guard_fail);
    c.x[10] = reinterpret_cast<uint64_t>(jb);
}
inline bool ctx_is_user(const Context& c) { return !(c.sstatus & 1 << 8) && c.pc; } // SPP = 0；全 0 = 還沒設定過
inline uint64_t ctx_sp(const Context& c) { return c.x[2]; }
inline void ctx_init_user(Context& c, uint64_t pc, uint64_t sp, uint64_t arg) {
    uint64_t s;
    asm volatile("csrr %0, sstatus" : "=r"(s));
    c = Context{};
    c.pc = pc;
    c.x[2] = sp;
    c.x[10] = arg;
    c.sstatus = (s & 3ull << 32) | 1 << 5; // UXL 照舊、SPIE（回去時開中斷）、SPP = 0、FS = 0
}
// 除錯用的編號：x0–x31 pc
constexpr int kRegs = 33, kRegPc = 32;
inline uint64_t ctx_reg(const Context& c, int i) { return !i ? 0 : i < 32 ? c.x[i] : c.pc; }
inline void ctx_set_reg(Context& c, int i, uint64_t v) { if (i) (i < 32 ? c.x[i] : c.pc) = v; }
inline bool ctx_step(Context&, bool) { return false; } // 沒有使用者模式的單步
// 系統呼叫的暫存器（zeton/abi.h）
inline uint64_t& ctx_d(Context& c) { return c.x[5]; }
inline uint64_t& ctx_mr(Context& c, int i) { return c.x[10 + i]; }
} // namespace zeton::arch
