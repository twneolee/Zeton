// Zeton — init：使用者空間的第一支程式
// 目前（階段一 S4）做完一輪自我檢查就停下來；監督服務、看板在 S7，主／備在 S8。
// 結果一行一項：「ok 3 - 名稱」，測試程式（os/scripts/test-qemu.sh、emulator/tests）只認這個格式。
#include <stddef.h>
#include <zeton/sys.h>

using namespace zeton;
using namespace zeton::sys;
using abi::InitInfo, abi::ThreadState;

extern "C" void* memset(void* d, int c, size_t n) { auto* p = static_cast<volatile uint8_t*>(d); while (n--) *p++ = uint8_t(c); return d; }
extern "C" void* memcpy(void* d, const void* s, size_t n) {
    auto* a = static_cast<volatile uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    while (n--) *a++ = *b++;
    return d;
}

namespace {

constexpr uint8_t R = abi::kRead, W = abi::kWrite, X = abi::kExec;
constexpr uint32_t kSelfCNode = abi::kSlotCNode, kSelfThread = abi::kSlotThread, kSelfAs = abi::kSlotAddressSpace;
constexpr uint64_t kPage = 4096, kWork = 0x10000000; // 測試用的虛擬位址
constexpr uint64_t kKernelText = 0xFFFFFFFF80200000ull;

const InitInfo* g_info;
int g_no = 0, g_bad = 0;

void check(const char* name, bool good) {
    if (!good) { ++g_bad; print("not "); }
    print("ok ");
    print_dec(uint64_t(++g_no));
    print(" - ");
    print(name);
    print("\n");
}

// ---- 一塊測試用的記憶體：用完撤銷整塊，裡面的東西和格子一次清乾淨 ----
uint32_t g_arena, g_first_slot, g_slot; // g_arena：1 MB 的 Untyped

uint32_t make(Type t, unsigned bits = 0) {
    uint32_t s = g_slot++;
    return call(g_arena, Method::Retype, t, bits, kSelfCNode, s, 1) == Status::Ok ? s : 0;
}
bool reset() {
    g_slot = g_first_slot;
    return call(kSelfCNode, Method::Revoke, g_arena) == Status::Ok;
}
// 對映一頁，缺頁表就補
Status map(uint32_t as, uint32_t frame, uint64_t va, uint8_t rights) {
    for (;;) {
        Msg m;
        Status s = invoke(&m, as, Method::Map, frame, va, rights, 0);
        if (s != Status::NoTable) return s;
        uint32_t t = make(Type::PageTable);
        if (!t || call(as, Method::MapTable, t, va) != Status::Ok) return Status::NoMemory;
    }
}
uint32_t page_at(uint64_t va, uint8_t rights, uint32_t as = kSelfAs) {
    uint32_t f = make(Type::Frame, 12);
    return f && map(as, f, va, rights) == Status::Ok ? f : 0;
}

struct Child {
    uint32_t thread = 0;
    ThreadState state() const {
        Msg m;
        return invoke(&m, thread, Method::GetRegs) == Status::Ok ? ThreadState(m.mr[2]) : ThreadState::Inactive;
    }
    uint64_t pc() const { Msg m; invoke(&m, thread, Method::GetRegs); return m.mr[0]; }
    bool wait(ThreadState want) const { // 讓出 CPU 直到它變成那個狀態；最多 2 秒
        for (uint64_t t0 = now(); now() - t0 < 2 * g_info->clock_hz;) {
            if (state() == want) return true;
            yield();
        }
        return false;
    }
};
// 在自己的位址空間裡開一條執行緒。n：第幾條（決定堆疊放哪裡）
Child spawn(void (*fn)(uint64_t), uint64_t arg, int n = 0, uint8_t prio = 63) {
    Child c;
    const uint64_t stack = kWork + 0x100000 + uint64_t(n) * 0x10000;
    uint32_t t = make(Type::Thread);
    if (!t || !page_at(stack, R | W)) return c;
    uint64_t sp = stack + kPage;
#if defined(__x86_64__)
    sp -= 8; // 像被 call 進來一樣
#endif
    if (call(t, Method::Configure, kSelfCNode, kSelfAs, 0) != Status::Ok || call(t, Method::SetPriority, prio) != Status::Ok ||
        call(t, Method::SetRegs, fn, sp, arg) != Status::Ok || call(t, Method::Resume) != Status::Ok) return c;
    c.thread = t;
    return c;
}
[[noreturn]] void stop_self(uint32_t thread) { for (;;) call(thread, Method::Suspend); }

volatile uint64_t g_shared[4];

// ---- 執行緒的內容 ----
void t_count(uint64_t i) { for (;;) g_shared[i] = g_shared[i] + 1; } // 從不讓出 CPU
void t_read(uint64_t a) { (void)*reinterpret_cast<volatile uint64_t*>(a); g_shared[0] = 99; for (;;) yield(); }
void t_write(uint64_t a) { *reinterpret_cast<volatile uint64_t*>(a) = 1; g_shared[0] = 99; for (;;) yield(); }
void t_jump(uint64_t a) { reinterpret_cast<void (*)()>(a)(); g_shared[0] = 99; for (;;) yield(); }
void t_privileged(uint64_t) {
#if defined(__x86_64__)
    asm volatile("cli");
#elif defined(__aarch64__)
    asm volatile("msr daifset, #2\n mrs x9, ttbr0_el1" ::: "x9");
#else
    asm volatile("csrw satp, zero");
#endif
    g_shared[0] = 99;
    for (;;) yield();
}
void t_port(uint64_t) {
#if defined(__x86_64__)
    asm volatile("outb %%al, $0x80" ::"a"(0));
#endif
    for (;;) yield();
}
void t_fpu(uint64_t) {
#if defined(__x86_64__)
    asm volatile("xorps %xmm0, %xmm0");
#elif defined(__aarch64__)
    asm volatile(".inst 0x9E6703E0"); // fmov d0, xzr
#else
    asm volatile(".word 0xF2050053"); // fmv.d.x f0, a0
#endif
    g_shared[0] = 99;
    for (;;) yield();
}
void t_break(uint64_t) {
#if defined(__x86_64__)
    asm volatile("int3");
#elif defined(__aarch64__)
    asm volatile("brk #0");
#else
    asm volatile("ebreak");
#endif
    g_shared[0] = 99;
    for (;;) yield();
}
void t_suicide(uint64_t) { // 撤銷自己所在的那塊記憶體：堆疊、執行緒物件都在裡面
    g_shared[1] = 1;
    call(kSelfCNode, Method::Revoke, g_arena);
    g_shared[1] = 2;
    for (;;) yield();
}
uint32_t g_low = 0; // 給 t_mark 停掉自己用
void t_mark(uint64_t i) { g_shared[i] = 7; for (;;) { if (i == 2) call(g_low, Method::Suspend); yield(); } }

// 放進另一個位址空間執行：在 *arg 寫 0x5A，再讀 init 的程式所在的位址（那邊沒有對映）
extern "C" const uint8_t blob_start[], blob_end[];
asm(".section .rodata.blob, \"a\"\n .balign 16\n .global blob_start\nblob_start:\n"
#if defined(__x86_64__)
    "movq $0x5A, (%rdi)\n mov $0x400000, %eax\n mov (%rax), %rax\n movq $0x5B, (%rdi)\n 1: jmp 1b\n"
#elif defined(__aarch64__)
    "mov x1, #0x5A\n str x1, [x0]\n mov x2, #0x400000\n ldr x3, [x2]\n mov x1, #0x5B\n str x1, [x0]\n 1: b 1b\n"
#else
    "li a1, 0x5A\n sd a1, 0(a0)\n lui a2, 0x400\n ld a3, 0(a2)\n li a1, 0x5B\n sd a1, 0(a0)\n 1: j 1b\n"
#endif
    ".global blob_end\nblob_end:\n .previous\n");

// 執行緒應該故障在 want 這個動作上，後面的程式沒跑到，其他人照常
bool faults(void (*fn)(uint64_t), uint64_t arg) {
    g_shared[0] = 0;
    Child c = spawn(fn, arg);
    bool ok = c.thread && c.wait(ThreadState::Faulted) && g_shared[0] == 0;
    return reset() && ok;
}

void run() {
    // 1. 拿到的東西對不對
    uint64_t ram = 0, dev = 0;
    for (uint32_t i = 0; i < g_info->untyped_count; ++i) {
        const auto& u = g_info->untyped[i];
        (u.device ? dev : ram) += 1ull << u.size_bits;
    }
    print("[init] ");
    print_dec(ram >> 20);
    print(" MiB RAM, ");
    print_dec(g_info->untyped_count);
    print(" untyped, free slots ");
    print_dec(g_info->free_first);
    print("-");
    print_dec(g_info->free_last);
    print("\n");
    g_slot = g_info->free_first;
    uint32_t arena = g_slot++;
    for (uint32_t i = 0; i < g_info->untyped_count && !g_arena; ++i) { // 核心已經從其中一塊切走 init 自己的 4 MB，那塊可能用完了
        const auto& u = g_info->untyped[i];
        if (!u.device && u.size_bits >= 20 && call(u.slot, Method::Retype, Type::Untyped, 20, kSelfCNode, arena, 1) == Status::Ok) g_arena = arena;
    }
    check("InitInfo", ram && dev && g_arena && g_info->free_first < g_info->free_last);
    g_first_slot = g_slot;

    // 2. 不該過的都要被擋
    check("bad capabilities are refused",
          call(0, Method::Retype) == Status::BadCap && call(4095, Method::Suspend) == Status::BadCap && call(1u << 30, Method::Suspend) == Status::BadCap &&
              call(kSelfThread, Method::Retype) == Status::BadOp && call(g_arena, Method::Suspend) == Status::BadOp &&
              call(kSelfCNode, Method::Copy, 0, 4095, 1) == Status::BadCap && call(kSelfCNode, Method::Copy, 4096, 0, 1) == Status::BadArg);
    Msg junk;
    check("unknown operations are refused", Status(raw(Op(99), 0, junk) & 0xFF) == Status::BadOp && Status(raw(Op::Call, 0, junk) & 0xFF) == Status::BadCap);

    // 3. 權利只會變少
    uint32_t ro = g_slot++, ro2 = g_slot++;
    check("rights only shrink", call(kSelfCNode, Method::Mint, ro, 0, kSelfThread, R, 0) == Status::Ok && call(ro, Method::SetPriority, 5) == Status::BadRights &&
                                    call(kSelfCNode, Method::Mint, ro2, 0, ro, R | W, 0) == Status::Ok && call(ro2, Method::SetPriority, 5) == Status::BadRights &&
                                    call(ro, Method::GetRegs) == Status::Ok && call(kSelfCNode, Method::Delete, ro2) == Status::Ok && call(kSelfCNode, Method::Delete, ro) == Status::Ok);
    reset();

    // 4. 記憶體
    auto* p = reinterpret_cast<volatile uint64_t*>(kWork);
    uint32_t f = page_at(kWork, R | W);
    bool ok = f && p[0] == 0 && p[511] == 0;
    p[3] = 42;
    uint32_t f2 = g_slot++; // 同一頁對映到第二個地方
    ok = ok && call(kSelfCNode, Method::Copy, f2, 0, f) == Status::Ok && map(kSelfAs, f2, kWork + 0x5000, R) == Status::Ok && p[0x5000 / 8 + 3] == 42;
    p[3] = 43;
    check("map a frame twice", ok && p[0x5000 / 8 + 3] == 43);
    check("bad mappings are refused",
          map(kSelfAs, f, kWork + 0x1000, R) == Status::SlotBusy && call(kSelfCNode, Method::Delete, f2) == Status::Ok &&
              call(kSelfAs, Method::Unmap, f) == Status::Ok && map(kSelfAs, f, kKernelText, R) == Status::BadArg && map(kSelfAs, f, abi::kUserTop, R) == Status::BadArg &&
              map(kSelfAs, f, 0, R) == Status::BadArg && map(kSelfAs, f, 0x1000, R) == Status::BadArg && map(kSelfAs, f, kWork + 8, R) == Status::BadArg &&
              map(kSelfAs, f, kWork, R | W | X) == Status::BadArg && map(kSelfAs, f, kWork, W) == Status::BadArg && map(kSelfAs, f, 0x400000, R | W) == Status::SlotBusy);
    reset();

    // 5. 執行緒：從不讓出 CPU 的也要輪得到別人
    g_shared[0] = 0;
    g_shared[1] = 0;
    Child a = spawn(t_count, 0, 0), b = spawn(t_count, 1, 1);
    uint64_t t0 = now(), mine = 0;
    while (now() - t0 < g_info->clock_hz / 5) ++mine; // 200 ms，三條輪流
    call(a.thread, Method::Suspend);
    call(b.thread, Method::Suspend);
    uint64_t x = g_shared[0], y = g_shared[1];
    yield();
    check("busy threads share the CPU", a.thread && b.thread && x > 1000 && y > 1000 && mine > 1000 && x < y * 4 && y < x * 4 && g_shared[0] == x);
    reset();
}

void run_faults() {
    // 6. 碰不到核心：只有犯錯的那條停下來
    check("kernel text is unreachable", faults(t_read, kKernelText) && faults(t_write, kKernelText) && faults(t_jump, kKernelText));
    check("direct map is unreachable", faults(t_read, 0xFFFF800040200000ull) && faults(t_read, 0xFFFFFFC080200000ull));
    check("null pointer and other non-canonical addresses", faults(t_read, 0) && faults(t_write, 0x8000) && faults(t_read, 0x8000000000000000ull) && faults(t_read, abi::kUserTop));
    check("own code is read-only, data is not executable", faults(t_write, 0x400000) && faults(t_jump, reinterpret_cast<uint64_t>(&g_shared[3]) & ~15ull));
    check("privileged instructions", faults(t_privileged, 0) && (g_info->arch != 0 || faults(t_port, 0)));
    check("fpu and breakpoint", faults(t_fpu, 0) && faults(t_break, 0));

    // 7. 另一個位址空間
    uint32_t as = make(Type::AddressSpace), code = page_at(kWork, R | W), data = page_at(kWork + kPage, R | W), t = make(Type::Thread);
    uint32_t code2 = g_slot++, data2 = g_slot++;
    memcpy(reinterpret_cast<void*>(kWork), blob_start, size_t(blob_end - blob_start));
    bool ok = as && code && data && t && call(kSelfCNode, Method::Copy, code2, 0, code) == Status::Ok && call(kSelfCNode, Method::Copy, data2, 0, data) == Status::Ok &&
              map(as, code2, 0x20000, R | X) == Status::Ok && map(as, data2, 0x30000, R | W) == Status::Ok &&
              call(t, Method::Configure, kSelfCNode, as, 0) == Status::Ok && call(t, Method::SetPriority, 63) == Status::Ok &&
              call(t, Method::SetRegs, 0x20000, 0, 0x30008) == Status::Ok && call(t, Method::Resume) == Status::Ok;
    Child c;
    c.thread = t;
    check("separate address spaces", ok && c.wait(ThreadState::Faulted) && *reinterpret_cast<volatile uint64_t*>(kWork + kPage + 8) == 0x5A && c.pc() > 0x20000 && c.pc() < 0x20020);
    // 抽走位址空間：執行緒停下來，不會拿著舊的頁表繼續跑
    g_shared[0] = 0;
    call(kSelfCNode, Method::Delete, t);
    t = make(Type::Thread);
    ok = call(t, Method::Configure, kSelfCNode, as, 0) == Status::Ok && call(t, Method::SetPriority, 63) == Status::Ok && call(t, Method::SetRegs, 0x20000, 0, 0x30008) == Status::Ok;
    ok = ok && call(kSelfCNode, Method::Revoke, as) == Status::Ok && call(t, Method::Resume) == Status::BadArg;
    check("revoking an address space stops its threads", ok);
    reset();

    // 8. 自己撤銷自己
    g_shared[1] = 0;
    Child s = spawn(t_suicide, 0);
    for (uint64_t t0 = now(); now() - t0 < g_info->clock_hz / 5 && g_shared[1] != 2;) yield();
    check("a thread can revoke itself", s.thread && g_shared[1] == 1 && call(s.thread, Method::GetRegs) == Status::BadCap);
    reset();

    // 9. 建立、銷毀 300 次，用的都是同一塊 1 MB：漏掉一點就會用完
    int n = 0;
    for (; n < 300; ++n) {
        g_shared[0] = 0;
        Child k = spawn(t_mark, 0);
        if (!k.thread) break;
        while (g_shared[0] != 7) yield();
        if (!reset()) break;
    }
    check("create and destroy 300 threads", n == 300);
}

// 放最後：優先權降下去就升不回來（不能給比自己高的）
void run_priorities() {
    reset();
    g_shared[2] = 0;
    Child low = spawn(t_mark, 2, 0, 10);
    g_low = low.thread;
    for (int i = 0; i < 100; ++i) yield();
    bool starved = g_shared[2] == 0; // 我是 63，再怎麼 yield 也輪不到它
    bool lowered = call(kSelfThread, Method::SetPriority, 0) == Status::BadArg && call(kSelfThread, Method::SetPriority, 9) == Status::Ok;
    yield();                         // 換它最優先了，寫完會把自己停掉，才又輪到我
    check("priorities", low.thread && starved && lowered && g_shared[2] == 7 && call(low.thread, Method::SetPriority, 11) == Status::BadRights);
}

} // namespace

extern "C" [[noreturn]] void zeton_main(const InitInfo* info) {
    g_info = info;
    print("[init] hello from user space\n");
    if (info->magic != abi::kInitInfoMagic) print("[init] bad InitInfo\n");
    else {
        run();
        run_faults();
        run_priorities();
        print(g_bad ? "[init] FAILED\n" : "[init] all ok\n");
    }
    stop_self(kSelfThread);
}
