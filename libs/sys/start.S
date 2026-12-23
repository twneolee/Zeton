// Zeton — 使用者程式的進入點：第一個參數由建立者給（init 是 InitInfo*），main 回來就把自己停掉
    .section .text.start, "ax"
    .global _start
_start:
#if defined(__x86_64__)
    xor     %ebp, %ebp
    call    zeton_main
#elif defined(__aarch64__)
    mov     x29, xzr
    mov     x30, xzr
    bl      zeton_main
#else
    .option push
    .option norelax
    la      gp, __global_pointer$
    .option pop
    li      s0, 0
    call    zeton_main
#endif
    // zeton_main 不會回來
