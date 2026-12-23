// Zeton — init：使用者空間的第一支程式
// 目前（階段一 S6）做完一輪自我檢查，就等主控台的按鍵（中斷 → 訊號 → 這裡）；監督服務、看板在 S7，主／備在 S8。
// 結果一行一項：「ok 3 - 名稱」，測試程式（scripts/test-qemu.sh、emulator/tests）只認這個格式。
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

// 另一個位址空間裡的伺服器：參數 = 端點的格子；MR1 加 1 就回覆
extern "C" const uint8_t server_start[], server_end[];
asm(".section .rodata.blob, \"a\"\n .balign 16\n .global server_start\nserver_start:\n"
#if defined(__x86_64__)
    "mov %rdi, %rbx\n shl $32, %rbx\n lea 3(%rbx), %rax\n syscall\n 1: inc %rsi\n lea 1(%rbx), %rax\n syscall\n jmp 1b\n"
#elif defined(__aarch64__)
    "lsl x19, x0, #32\n add x8, x19, #3\n svc #0\n 1: add x1, x1, #1\n add x8, x19, #1\n svc #0\n b 1b\n"
#else
    "slli s1, a0, 32\n addi t0, s1, 3\n ecall\n 1: addi a1, a1, 1\n addi t0, s1, 1\n ecall\n j 1b\n"
#endif
    ".global server_end\nserver_end:\n .previous\n");
static_assert(int(Op::ReplyRecv) == 1 && int(Op::Recv) == 3);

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
    print("[z-init] ");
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

// ---- IPC ----
uint32_t g_ep = 0;      // 給下面的執行緒用
uint32_t g_ep_ro = 0, g_reply_slot = 0;

void t_server(uint64_t) { // 回覆：每個字加上 badge
    Msg m;
    uint32_t badge = 0;
    ipc(Op::Recv, g_ep, m, &badge);
    for (;;) {
        for (auto& v : m.mr) v += badge;
        ipc(Op::ReplyRecv, g_ep, m, &badge);
    }
}
void t_client(uint64_t ep) { // 一直呼叫，錯了就記下來
    for (uint64_t n = 1;; ++n) {
        Msg m;
        m.mr[0] = n;
        m.mr[6] = ep << 32 | n;
        if (ipc(Op::Call, uint32_t(ep), m) != Status::Ok || m.mr[0] != n + ep || m.mr[6] != (ep << 32 | n) + ep) g_shared[3] = 1;
        g_shared[ep - g_ep] = n;
    }
}
void t_once(uint64_t op) { // 做一次就把結果留在 g_shared[0]
    Msg m;
    m.mr[0] = 5;
    g_shared[1] = 1;
    Status s = ipc(Op(op), g_ep, m);
    g_shared[2] = m.mr[0];
    g_shared[0] = 100 + uint64_t(s);
    for (;;) yield();
}
bool wait_for(volatile uint64_t& v, uint64_t want) {
    for (uint64_t t0 = now(); now() - t0 < 2 * g_info->clock_hz; yield()) if (v == want) return true;
    return false;
}

// 來回 n 次，回傳一共花了多少時鐘
uint64_t round_trips(uint32_t ep, int n, uint32_t adds, bool& ok) { // adds：伺服器會在 MR1 加多少
    Msg m;
    uint64_t t0 = now();
    for (int i = 0; i < n; ++i) {
        m.tag = 7;
        m.mr[0] = uint64_t(i);
        raw(Op::Call, ep, m);
        if (m.mr[0] != uint64_t(i) + adds) ok = false;
    }
    return now() - t0;
}
void report_ipc(const char* what, uint64_t ticks, int n) { // emulator/tests 用這兩行之間的指令數算每次多少
    print("[z-init] ipc ");
    print(what);
    print(" ");
    print_dec(uint64_t(n));
    print(" round trips, ");
    print_dec(ticks * 1000000 / (g_info->clock_hz / 1000) / uint64_t(n));
    print(" ns each\n");
}
// 用格子的編號當 badge，伺服器會加到每個字上
uint32_t badged(uint32_t ep) {
    uint32_t s = g_slot++;
    return call(kSelfCNode, Method::Mint, s, 0, ep, W | abi::kGrant, s) == Status::Ok ? s : 0;
}

void run_ipc() {
    reset();
    Msg m;
    g_ep = make(Type::Endpoint);
    Child server = spawn(t_server, 0);
    uint32_t me = badged(g_ep);
    m.tag = 7;
    for (int i = 0; i < 7; ++i) m.mr[i] = uint64_t(i) << 40 | 7;
    bool ok = server.thread && me && ipc(Op::Call, me, m) == Status::Ok;
    for (int i = 0; i < 7; ++i) ok = ok && m.mr[i] == (uint64_t(i) << 40 | 7) + me;
    check("call and reply carry seven words and a badge", ok);

    // 一萬次來回；兩條路徑都量，結果要一樣
    Msg off, on;
    off.mr[0] = 1;
    uint64_t fast = round_trips(me, 10000, me, ok);
    report_ipc("fast", fast, 10000);
    raw(Op::DebugIpc, 0, off);
    uint64_t slow = round_trips(me, 10000, me, ok);
    report_ipc("slow", slow, 10000);
    raw(Op::DebugIpc, 0, on);
    check("20000 round trips", ok);

    // 該擋的
    m = Msg{};
    g_ep_ro = g_slot++;
    call(kSelfCNode, Method::Mint, g_ep_ro, 0, g_ep, R, 0);
    Msg fake;
    fake.tag = uint64_t(0xFFFFFFFE) << 32; // 假的故障訊息
    check("ipc errors are reported", ipc(Op::Call, g_ep_ro, m) == Status::BadRights && ipc(Op::Recv, me, m) == Status::BadRights && ipc(Op::Send, 0, m) == Status::BadCap &&
                                         ipc(Op::Send, kSelfThread, m) == Status::BadOp && ipc(Op::Send, me, fake) == Status::BadArg && ipc(Op::Reply, 0, m) == Status::Aborted &&
                                         ipc(Op::TryRecv, g_ep, m) == Status::WouldBlock);

    // 伺服器在另一個位址空間：每次都要換頁表
    reset();
    g_ep = make(Type::Endpoint);
    uint32_t as = make(Type::AddressSpace), code = page_at(kWork, R | W), code2 = g_slot++, t = make(Type::Thread);
    memcpy(reinterpret_cast<void*>(kWork), server_start, size_t(server_end - server_start));
    ok = as && code && t && call(kSelfCNode, Method::Copy, code2, 0, code) == Status::Ok && map(as, code2, 0x20000, R | X) == Status::Ok &&
         call(t, Method::Configure, kSelfCNode, as, 0) == Status::Ok && call(t, Method::SetPriority, 63) == Status::Ok &&
         call(t, Method::SetRegs, 0x20000, 0, g_ep) == Status::Ok && call(t, Method::Resume) == Status::Ok;
    if (ok) {
        report_ipc("cross-space fast", round_trips(g_ep, 10000, 1, ok), 10000);
        raw(Op::DebugIpc, 0, off);
        report_ipc("cross-space slow", round_trips(g_ep, 10000, 1, ok), 10000);
        raw(Op::DebugIpc, 0, on);
    }
    check("20000 round trips to another address space", ok);

    // 兩個客戶用不同的 badge；同級的第三條（我）照樣輪得到
    reset();
    g_ep = make(Type::Endpoint);
    uint32_t a = badged(g_ep), b = badged(g_ep);
    for (int i = 0; i < 4; ++i) g_shared[i] = 0;
    ok = a == g_ep + 1 && b == g_ep + 2 && spawn(t_server, 0, 0).thread && spawn(t_client, a, 1).thread && spawn(t_client, b, 2).thread;
    uint64_t t0 = now(), mine = 0;
    while (now() - t0 < g_info->clock_hz / 5) ++mine;
    check("two clients and a busy bystander", ok && g_shared[1] > 100 && g_shared[2] > 100 && mine > 1000 && g_shared[3] == 0);

    // 送的人先到、收的人先到；不等的版本
    reset();
    g_ep = make(Type::Endpoint);
    g_shared[0] = 0;
    m = Msg{};
    ok = ipc(Op::TrySend, g_ep, m) == Status::WouldBlock;
    Child s = spawn(t_once, uint64_t(Op::Send));
    ok = ok && s.wait(ThreadState::SendWait) && g_shared[0] == 0 && ipc(Op::Recv, g_ep, m) == Status::Ok && m.mr[0] == 5 && wait_for(g_shared[0], 100);
    call(kSelfCNode, Method::Delete, s.thread);
    g_shared[0] = 0;
    s = spawn(t_once, uint64_t(Op::Recv), 1);
    m = Msg{};
    m.mr[0] = 77;
    ok = ok && s.wait(ThreadState::RecvWait) && ipc(Op::TrySend, g_ep, m) == Status::Ok && wait_for(g_shared[0], 100) && g_shared[2] == 77;
    check("send and receive in either order", ok);

    // 權能轉送：把一頁記憶體交給我，我這邊本來沒有它
    reset();
    g_ep = make(Type::Endpoint);
    uint32_t frame = make(Type::Frame, 12), box = g_slot++;
    g_shared[0] = 0;
    s = spawn(t_once, uint64_t(Op::Call), 0);
    ok = s.wait(ThreadState::SendWait) && call(kSelfThread, Method::SetRecvSlot, box) == Status::Ok;
    m = Msg{};
    ok = ok && ipc(Op::Recv, g_ep, m) == Status::Ok && !(m.tag & kTagCap) && m.mr[0] == 5; // 沒帶權能的訊息
    // 反過來：回覆時帶一個給它。它沒準備格子 → 收不到，訊息照到
    m = Msg{};
    m.tag = kTagCap | 7;
    m.mr[0] = 9;
    m.mr[6] = frame;
    ok = ok && ipc(Op::Reply, 0, m) == Status::Ok && wait_for(g_shared[0], 100) && g_shared[2] == 9;
    call(kSelfCNode, Method::Delete, s.thread);
    // 請另一條執行緒送給我
    static uint32_t s_frame;
    s_frame = frame;
    s = spawn([](uint64_t) {
        for (;;) {
            Msg x;
            x.tag = kTagCap | 7;
            x.mr[6] = s_frame;
            ipc(Op::Send, g_ep, x);
        }
    }, 0, 1);
    ok = ok && ipc(Op::Recv, g_ep, m) == Status::Ok && (m.tag & kTagCap) && m.mr[6] == box && map(kSelfAs, box, kWork, R | W) == Status::Ok;
    if (ok) *reinterpret_cast<volatile uint64_t*>(kWork) = 1;
    ok = ok && ipc(Op::Recv, g_ep, m) == Status::Ok && !(m.tag & kTagCap) && m.mr[6] == 0; // 格子滿了：第二個放不進去
    // 原來的主人撤銷 → 轉送出去的也沒了，對映一起拿掉
    ok = ok && call(kSelfCNode, Method::Revoke, frame) == Status::Ok && call(kSelfAs, Method::Map, box, kWork, R, 0) == Status::BadCap;
    call(kSelfThread, Method::SetRecvSlot, 0);
    check("capabilities travel with messages and can be revoked", ok);

    // 晚點再回：把呼叫者存成 Reply 權能，先服務別人
    reset();
    g_ep = make(Type::Endpoint);
    g_reply_slot = g_slot++;
    g_shared[0] = 0;
    s = spawn(t_once, uint64_t(Op::Call));
    Msg slot;
    slot.mr[0] = g_reply_slot;
    ok = ipc(Op::Recv, g_ep, m) == Status::Ok && ipc(Op::SaveReply, 0, slot) == Status::Ok && ipc(Op::TryRecv, g_ep, m) == Status::WouldBlock &&
         s.state() == ThreadState::ReplyWait && g_shared[0] == 0;
    m = Msg{};
    m.mr[0] = 21;
    ok = ok && ipc(Op::Reply, g_reply_slot, m) == Status::Ok && wait_for(g_shared[0], 100) && g_shared[2] == 21 && ipc(Op::Reply, g_reply_slot, m) == Status::BadCap;
    check("replies can be saved for later", ok);

    // 對方消失時不會永遠等下去：端點沒了、Reply 權能被丟掉、伺服器被銷毀
    ok = true;
    for (int way = 0; way < 3; ++way) {
        reset();
        g_ep = make(Type::Endpoint);
        g_reply_slot = g_slot++;
        g_shared[0] = 0;
        Child srv;
        if (way == 2) srv = spawn([](uint64_t) { Msg x; ipc(Op::Recv, g_ep, x); g_shared[3] = 1; for (;;) yield(); }, 0, 1);
        g_shared[3] = 0;
        s = spawn(t_once, uint64_t(Op::Call));
        if (way == 0) ok = ok && s.wait(ThreadState::SendWait) && call(kSelfCNode, Method::Delete, g_ep) == Status::Ok;
        if (way == 1) {
            slot = Msg{};
            slot.mr[0] = g_reply_slot;
            ok = ok && ipc(Op::Recv, g_ep, m) == Status::Ok && ipc(Op::SaveReply, 0, slot) == Status::Ok && call(kSelfCNode, Method::Delete, g_reply_slot) == Status::Ok;
        }
        if (way == 2) ok = ok && wait_for(g_shared[3], 1) && call(kSelfCNode, Method::Delete, srv.thread) == Status::Ok;
        ok = ok && wait_for(g_shared[0], 100 + uint64_t(Status::Aborted));
    }
    check("waiting ends when the other side disappears", ok);
}

// ---- 訊號、計時器、故障、中斷線 ----
constexpr uint64_t kSignalTag = uint64_t(abi::kLabelSignal) << 32 | 1, kFaultTag = uint64_t(abi::kLabelFault) << 32 | 5;
uint32_t g_note = 0;

Status signal(uint32_t cap, uint64_t bits = 0) {
    Msg m;
    m.mr[0] = bits;
    return ipc(Op::Send, cap, m);
}
uint32_t with_badge(uint32_t cap, uint32_t badge, uint8_t rights) {
    uint32_t s = g_slot++;
    return call(kSelfCNode, Method::Mint, s, 0, cap, rights, badge) == Status::Ok ? s : 0;
}

void run_signals() {
    // 沒人在等就記著，收的時候一次拿走；有人在等就叫醒它
    reset();
    g_ep = make(Type::Notification); // t_once 在 g_ep 上做事
    uint32_t b4 = with_badge(g_ep, 4, W);
    Msg m;
    bool ok = ipc(Op::TryRecv, g_ep, m) == Status::WouldBlock && signal(b4) == Status::Ok && signal(b4) == Status::Ok && signal(g_ep, 1ull << 40) == Status::Ok &&
              ipc(Op::Recv, g_ep, m) == Status::Ok && m.tag == kSignalTag && m.mr[0] == (1ull << 40 | 4) && ipc(Op::TryRecv, g_ep, m) == Status::WouldBlock;
    ok = ok && signal(g_ep) == Status::BadArg && ipc(Op::Recv, b4, m) == Status::BadRights && ipc(Op::Call, g_ep, m) == Status::BadOp;
    g_shared[0] = 0;
    Child s = spawn(t_once, uint64_t(Op::Recv));
    ok = ok && s.wait(ThreadState::RecvWait) && signal(b4) == Status::Ok && wait_for(g_shared[0], 100) && g_shared[2] == 4;
    check("signals add up and wake a waiter", ok);

    // 綁定之後，一條執行緒同時等請求和訊號
    reset();
    g_ep = make(Type::Endpoint);
    g_note = make(Type::Notification);
    ok = call(kSelfThread, Method::BindNotification, g_note) == Status::Ok && signal(g_note, 8) == Status::Ok && ipc(Op::Recv, g_ep, m) == Status::Ok && m.tag == kSignalTag && m.mr[0] == 8;
    s = spawn([](uint64_t) { // 先送一個請求，再發一個訊號
        Msg x;
        x.mr[0] = 5;
        ipc(Op::Call, g_ep, x);
        signal(g_note, 16);
        for (;;) yield();
    }, 0);
    ok = ok && s.thread && call(s.thread, Method::BindNotification, g_note) == Status::SlotBusy;
    m = Msg{};
    ok = ok && ipc(Op::Recv, g_ep, m) == Status::Ok && m.mr[0] == 5 && ipc(Op::ReplyRecv, g_ep, m) == Status::Ok && m.tag == kSignalTag && m.mr[0] == 16;
    check("one thread waits for requests and signals", ok);

    // 計時器：不會早到，也不會晚太多；等的時候 CPU 是閒的
    const uint64_t ms = g_info->clock_hz / 1000;
    uint64_t t0 = now();
    ok = call(kSelfThread, Method::SetTimer, t0 + 30 * ms, 2) == Status::Ok && ipc(Op::Recv, g_note, m) == Status::Ok && m.mr[0] == 2;
    uint64_t took = now() - t0;
    ok = ok && took >= 30 * ms && took < 500 * ms;
    ok = ok && call(kSelfThread, Method::SetTimer, now() + 20 * ms, 2) == Status::Ok && call(kSelfThread, Method::SetTimer, 0) == Status::Ok; // 取消
    for (t0 = now(); now() - t0 < 40 * ms;) {}
    ok = ok && ipc(Op::TryRecv, g_note, m) == Status::WouldBlock && call(kSelfThread, Method::SetTimer, 1, 2) == Status::Ok && ipc(Op::Recv, g_note, m) == Status::Ok; // 過去的時間：馬上
    ok = ok && call(kSelfThread, Method::SetTimer, 1, 0) == Status::BadArg && call(kSelfThread, Method::BindNotification, 0) == Status::Ok && call(kSelfThread, Method::SetTimer, 1, 2) == Status::BadArg;
    check("timers", ok);
}

// 故障後繼續：每個暫存器都要和當時一樣，區域變數留在暫存器裡就看得出來
void t_needs_page(uint64_t a) {
    uint64_t x = a * 3, y = a ^ 0x55, z = a + 7;
    asm volatile("" : "+r"(x), "+r"(y), "+r"(z));
    uint64_t v = *reinterpret_cast<volatile uint64_t*>(a);
    asm volatile("" : "+r"(x), "+r"(y), "+r"(z));
    g_shared[1] = x == a * 3 && y == (a ^ 0x55) && z == a + 7;
    g_shared[0] = v + 1;
    for (;;) yield();
}
Child spawn_watched(void (*fn)(uint64_t), uint64_t arg, uint32_t fault_ep) {
    Child c = spawn(fn, arg, 0, 1); // 先用低優先權建立：設好故障端點以前不能跑
    if (!c.thread || call(c.thread, Method::Suspend) != Status::Ok || call(c.thread, Method::Configure, kSelfCNode, kSelfAs, fault_ep) != Status::Ok ||
        call(c.thread, Method::SetPriority, 63) != Status::Ok || call(c.thread, Method::Resume) != Status::Ok) c.thread = 0;
    return c;
}

void run_fault_ipc() {
    constexpr uint64_t kHole = kWork + 0x40000; // 還沒對映
    Msg m;
    uint32_t badge = 0;
    // 缺頁：收到訊息、補一頁、請它重來
    reset();
    g_ep = make(Type::Endpoint);
    uint32_t ep = with_badge(g_ep, 77, W), page = make(Type::Frame, 12);
    g_shared[0] = 0;
    g_shared[1] = 0;
    Child c = spawn_watched(t_needs_page, kHole + 16, ep);
    bool ok = c.thread && ipc(Op::Recv, g_ep, m, &badge) == Status::Ok && m.tag == kFaultTag && badge == 77 && m.mr[0] == uint64_t(abi::FaultKind::Page) && m.mr[2] == kHole + 16 &&
              m.mr[3] == 1 && m.mr[1] == c.pc() && c.state() == ThreadState::Faulted && g_shared[0] == 0;
    ok = ok && map(kSelfAs, page, kHole, R | W) == Status::Ok;
    if (ok) *reinterpret_cast<volatile uint64_t*>(kHole + 16) = 41;
    m = Msg{};
    ok = ok && ipc(Op::Reply, 0, m) == Status::Ok && wait_for(g_shared[0], 42) && g_shared[1] == 1;
    check("a page fault is repaired and retried", ok);

    // 斷點：從下一條繼續（除錯器會這樣做）；不救的話就停著
    reset();
    g_ep = make(Type::Endpoint);
    g_shared[0] = 0;
    c = spawn_watched(t_break, 0, g_ep);
    ok = c.thread && ipc(Op::Recv, g_ep, m) == Status::Ok && m.mr[0] == uint64_t(abi::FaultKind::Break);
    uint64_t pc = m.mr[1];
    if (g_info->arch != 0) pc += 4; // x86 的 int3 執行完才停，pc 已經在下一條
    m = Msg{};
    m.tag = uint64_t(abi::kFaultResumeAt) << 32 | 1;
    m.mr[0] = pc;
    ok = ok && ipc(Op::Reply, 0, m) == Status::Ok && wait_for(g_shared[0], 99);
    reset();
    g_ep = make(Type::Endpoint);
    g_shared[0] = 0;
    c = spawn_watched(t_privileged, 0, g_ep);
    ok = ok && c.thread && ipc(Op::Recv, g_ep, m) == Status::Ok && m.mr[0] != uint64_t(abi::FaultKind::Page);
    m = Msg{};
    m.tag = uint64_t(abi::kFaultStop) << 32;
    ok = ok && ipc(Op::Reply, 0, m) == Status::Ok && c.state() == ThreadState::Faulted;
    for (int i = 0; i < 20; ++i) yield();
    check("faults can be skipped or left stopped", ok && c.state() == ThreadState::Faulted && g_shared[0] == 0);

    // 負責的人不見了：故障的人停著，不會自己又跑起來
    reset();
    g_ep = make(Type::Endpoint);
    g_shared[0] = 0;
    c = spawn_watched(t_read, 0, g_ep);
    ok = c.thread && ipc(Op::Recv, g_ep, m) == Status::Ok;
    uint32_t save = g_slot++;
    m = Msg{};
    m.mr[0] = save;
    ok = ok && ipc(Op::SaveReply, 0, m) == Status::Ok && call(kSelfCNode, Method::Delete, save) == Status::Ok;
    for (int i = 0; i < 20; ++i) yield();
    check("a fault without a handler stays stopped", ok && c.state() == ThreadState::Faulted && call(c.thread, Method::Resume) == Status::SlotBusy);
}

void run_irq_caps() {
    reset();
    constexpr uint32_t kControl = abi::kSlotIrqControl;
    const uint32_t line = g_info->console_irq, h = g_slot++, h2 = g_slot++, n = make(Type::Notification), ro = with_badge(n, 0, R);
    bool ok = call(kControl, Method::IrqGet, 100000, h) == Status::BadArg &&
              (g_info->arch == 0 || call(kControl, Method::IrqGet, g_info->arch == 1 ? 27 : 0, h) == Status::BadArg); // 核心自己的計時器／不存在的 0 號
    if (line) {
        ok = ok && call(kControl, Method::IrqGet, line, h) == Status::Ok && call(kControl, Method::IrqGet, line, h2) == Status::SlotBusy && call(h, Method::IrqAck) == Status::BadArg &&
             call(h, Method::IrqBind, ro, 1) == Status::BadRights && call(h, Method::IrqBind, n, 0) == Status::BadArg && call(h, Method::IrqBind, n, 1) == Status::Ok && call(h, Method::IrqAck) == Status::Ok;
        ok = ok && call(kSelfCNode, Method::Delete, h) == Status::Ok && call(kControl, Method::IrqGet, line, h2) == Status::Ok && call(kSelfCNode, Method::Revoke, kControl) == Status::Ok &&
             call(h2, Method::IrqAck) == Status::BadCap;
    }
    check("interrupt lines are handed out once", ok);
}

// 主控台的驅動：中斷 → 訊號 → 讀字。最後才進來，不會離開
void serve_console() {
    reset();
    const uint32_t h = g_slot++, n = make(Type::Notification);
    if (!g_info->console_irq || call(abi::kSlotIrqControl, Method::IrqGet, g_info->console_irq, h) != Status::Ok || call(h, Method::IrqBind, n, 1) != Status::Ok) return;
    auto drain = [] {
        for (;;) {
            Msg m;
            raw(Op::DebugGetc, 0, m);
            if (int64_t(m.mr[0]) < 0) return;
            print("[z-init] key ");
            print_dec(m.mr[0]);
            print("\n");
        }
    };
    for (;;) {
        Msg m;
        drain();
        call(h, Method::IrqAck);
        drain(); // 遮著的時候才到的字，上緣觸發的線不會再通知一次
        if (ipc(Op::Recv, n, m) != Status::Ok) return;
    }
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
    print("[z-init] hello from user space\n");
    if (info->magic != abi::kInitInfoMagic) print("[z-init] bad InitInfo\n");
    else {
        run();
        run_faults();
        run_ipc();
        run_signals();
        run_fault_ipc();
        run_irq_caps();
        run_priorities();
        print(g_bad ? "[z-init] FAILED\n" : "[z-init] all ok\n");
        serve_console();
    }
    stop_self(kSelfThread);
}
