// aarch64 的暫存器現場（順序和 entry.S 的 zeton_vector_common 相同）
#pragma once
#include <stdint.h>
extern "C" void zeton_guard_fail();
namespace zeton::arch {
struct Context {
    uint64_t x[31];
    uint64_t sp, elr, spsr; // sp = SP_EL0（kmod 和使用者程式都用它；SP_EL1 只給例外處理）
};
struct JumpBuf { uint64_t r[13]; }; // x19–x30 sp
inline uint64_t ctx_pc(const Context& c) { return c.elr; }
inline bool ctx_irqs_on(const Context& c) { return !(c.spsr & 1 << 7); }
inline void ctx_unwind(Context& c, JumpBuf* jb) {
    c.elr = reinterpret_cast<uint64_t>(&zeton_guard_fail);
    c.x[0] = reinterpret_cast<uint64_t>(jb);
}
} // namespace zeton::arch
