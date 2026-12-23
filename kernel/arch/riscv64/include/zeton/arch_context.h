// riscv64 的暫存器現場（順序和 entry.S 的 zeton_trap 相同）
#pragma once
#include <stdint.h>
extern "C" void zeton_guard_fail();
namespace zeton::arch {
struct Context {
    uint64_t x[32]; // x[0] 不用
    uint64_t pc, sstatus;
};
struct JumpBuf { uint64_t r[14]; }; // ra sp s0–s11
inline uint64_t ctx_pc(const Context& c) { return c.pc; }
inline bool ctx_irqs_on(const Context& c) { return c.sstatus & 1 << 5; } // SPIE = 進來以前的 SIE
inline void ctx_unwind(Context& c, JumpBuf* jb) {
    c.pc = reinterpret_cast<uint64_t>(&zeton_guard_fail);
    c.x[10] = reinterpret_cast<uint64_t>(jb);
}
} // namespace zeton::arch
