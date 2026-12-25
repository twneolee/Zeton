// Zeton UEFI Loader — 看著韌體的 ExitBootServices（x86_64，只在收日誌的開機用）
//
// 有的筆電叫了 ExitBootServices 就不回來（Acer TMP214-54），那時候沒有鍵盤、沒有序列埠、日誌也存不了。
// 所以呼叫以前先裝好：
//   例外：IDT 的 0–31 換成這裡的。韌體出錯時，畫面上看得到是哪一種、在哪個模組
//   卡住：8 秒沒回來就用 NMI 打斷（關了中斷也收得到）。來源有兩個，哪個先到都可以：
//         HPET 的 FSB 中斷（CPU 停在 hlt 也會來）、CPU 的週期計數器（HPET 被韌體關掉也會來）
// 打斷以後把停在哪裡、從哪裡叫進來的寫在畫面上，等 20 秒讓人拍照，然後不等韌體了，直接往下開機。
// 韌體如果是停在 SMM 裡，NMI 進不去，畫面就不會有字：這也分得出來。
#include "loader.h"
#include "watch.h"

namespace uefi::watch {
namespace {

struct Module { uint64_t base, size; char name[40]; };
constexpr int kMaxModules = 512;
Module g_mod[kMaxModules];
int g_mods = 0;
uint64_t g_hz = 0;
int g_row = 0;
bool g_quiet = false; // 正在試畫面還在不在：出錯就算了，不要再畫

// 韌體模組的名字：FV 裡的 UI 名稱 → PDB 檔名 → GUID
struct FirmwareVolume2 {
    void *GetAttr, *SetAttr, *ReadFile;
    EFI_STATUS(EFIAPI* ReadSection)(FirmwareVolume2*, const EFI_GUID*, uint8_t, UINTN, void**, UINTN*, uint32_t*);
};
constexpr EFI_GUID kFv2Guid = {0x220e73b6, 0x6bdb, 0x4413, {0x84, 0x05, 0xb9, 0x74, 0xb1, 0x08, 0x61, 0x9a}};

template <class T> T peek(uint64_t a) {
    T v;
    for (size_t i = 0; i < sizeof v; ++i) reinterpret_cast<uint8_t*>(&v)[i] = reinterpret_cast<const volatile uint8_t*>(a)[i];
    return v;
}

bool pdb_name(const Module& m, char (&out)[40]) {
    if (m.size < 0x400 || peek<uint16_t>(m.base) != 0x5A4D) return false;
    const uint32_t pe = peek<uint32_t>(m.base + 0x3C);
    if (pe > m.size - 0x200 || peek<uint32_t>(m.base + pe) != 0x4550 || peek<uint16_t>(m.base + pe + 24) != 0x20B) return false;
    const uint32_t dir = peek<uint32_t>(m.base + pe + 24 + 112 + 48), len = peek<uint32_t>(m.base + pe + 24 + 112 + 52);
    for (uint32_t e = 0; e + 28 <= len && dir + e + 28 <= m.size; e += 28) {
        if (peek<uint32_t>(m.base + dir + e + 12) != 2) continue;
        const uint32_t rva = peek<uint32_t>(m.base + dir + e + 20);
        if (!rva || rva + 32 > m.size || peek<uint32_t>(m.base + rva) != 0x53445352) return false; // "RSDS"
        const char* s = reinterpret_cast<const char*>(m.base + rva + 24);
        int n = 0;
        for (int i = 0; i < 300 && s[i]; ++i) {
            if (s[i] == '/' || s[i] == '\\') n = 0;
            else if (n < 39) out[n++] = s[i];
        }
        out[n] = 0;
        return n > 0;
    }
    return false;
}

void name_module(EFI_BOOT_SERVICES* bs, EFI_LOADED_IMAGE_PROTOCOL* li, Module& m) {
    auto* p = static_cast<const uint8_t*>(li->FilePath);
    Line guid;
    if (p && p[0] == 4 && p[1] == 6) { // Media／FV 檔案：後面是 GUID
        const EFI_GUID id = peek<EFI_GUID>(reinterpret_cast<uint64_t>(p + 4));
        FirmwareVolume2* fv = nullptr;
        void* ui = nullptr;
        UINTN size = 0;
        uint32_t auth = 0;
        if (!EFI_ERROR(bs->HandleProtocol(li->DeviceHandle, &kFv2Guid, reinterpret_cast<void**>(&fv))) && fv &&
            !EFI_ERROR(fv->ReadSection(fv, &id, 0x15, 0, &ui, &size, &auth)) && ui) {
            int n = 0;
            for (auto* c = static_cast<const CHAR16*>(ui); n < 39 && UINTN(n) * 2 < size && c[n]; ++n) m.name[n] = c[n] < 0x7F ? char(c[n]) : '?';
            m.name[n] = 0;
            bs->FreePool(ui);
            if (n) return;
        }
        guid.hex(id.d1).c('-').hex(id.d2).c('-').hex(id.d3);
    }
    if (pdb_name(m, m.name)) return;
    const char* s = guid.text();
    int n = 0;
    for (; s[n] && n < 39; ++n) m.name[n] = s[n];
    m.name[n] = 0;
}

const Module* module_at(uint64_t a) {
    for (int i = 0; i < g_mods; ++i)
        if (a >= g_mod[i].base && a - g_mod[i].base < g_mod[i].size) return &g_mod[i];
    return nullptr;
}

void say(Line& l) { // 畫面上一行，日誌裡也一行
    splash::note(g_row++, l.text());
    log().s("watch: ").s(l.text()).end();
}
Line& where(Line& l, uint64_t a) {
    l.hex(a);
    if (const Module* m = module_at(a)) l.s("  ").s(m->name[0] ? m->name : "(no name)").s(" +").hex(a - m->base);
    return l;
}

// ---- CPU ----
inline uint64_t rdmsr(uint32_t r) { uint32_t lo, hi; asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(r)); return uint64_t(hi) << 32 | lo; }
inline void wrmsr(uint32_t r, uint64_t v) { asm volatile("wrmsr" ::"c"(r), "a"(uint32_t(v)), "d"(uint32_t(v >> 32))); }
inline uint64_t rdtsc() { uint32_t lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return uint64_t(hi) << 32 | lo; }
struct Cpuid { uint32_t a, b, c, d; };
inline Cpuid cpuid(uint32_t leaf) { Cpuid r; asm volatile("cpuid" : "=a"(r.a), "=b"(r.b), "=c"(r.c), "=d"(r.d) : "a"(leaf), "c"(0)); return r; }
inline volatile uint64_t& r64(uint64_t a) { return *reinterpret_cast<volatile uint64_t*>(a); }

void lapic_perf(uint32_t v) { // LVT 的效能計數器那一格
    const uint64_t base = rdmsr(0x1B);
    if (base & 1 << 10) wrmsr(0x834, v);
    else if (base & 1 << 11) *reinterpret_cast<volatile uint32_t*>((base & 0xFFFFFF000ull) + 0x340) = v;
}

// 來源一：HPET。用一個韌體沒在用、可以直接送訊息的計時器
uint64_t g_hpet = 0, g_hpet_timer = 0, g_hpet_cfg = 0, g_hpet_old = 0;
bool arm_hpet(uint64_t base, unsigned seconds) {
    if (!base) return false;
    const uint64_t cap = r64(base), fs = cap >> 32;
    if (!fs || fs > 100000000) return false;
    for (int t = int(cap >> 8 & 31); t > 0; --t) {
        const uint64_t at = base + 0x100 + 0x20 * uint64_t(t), c = r64(at);
        if (!(c & 1 << 15) || c & 1 << 2) continue;
        g_hpet = base; g_hpet_timer = at; g_hpet_old = c; g_hpet_cfg = r64(base + 0x10);
        r64(at + 0x10) = (0xFEE00000ull | uint64_t(cpuid(1).b >> 24) << 12) << 32 | 0x400; // 送給這顆 CPU，種類 NMI
        r64(at) = (c & ~0x4Aull) | 1 << 14;                                                // 一次、邊緣觸發、直接送
        r64(at + 8) = r64(base + 0xF0) + seconds * (1000000000000000ull / fs);
        r64(at) = r64(at) | 1 << 2;
        r64(base + 0x10) = g_hpet_cfg | 1;
        return true;
    }
    return false;
}
// 來源二：固定計數器 1（跑了幾個週期），溢位時送 NMI
bool g_pmu = false;
bool arm_pmu(unsigned seconds) {
    if (cpuid(0).a < 10) return false;
    const Cpuid p = cpuid(10);
    const unsigned bits = p.d >> 5 & 0xFF;
    if ((p.a & 0xFF) < 2 || (p.d & 31) < 2 || bits < 40 || bits > 63) return false;
    wrmsr(0x38F, 0);
    wrmsr(0x38D, 0);
    wrmsr(0x30A, (1ull << bits) - seconds * g_hz); // 睿頻時快一點，沒關係
    wrmsr(0x390, 1ull << 33);
    lapic_perf(0x400);
    wrmsr(0x38D, 0x90);
    wrmsr(0x38F, 1ull << 33);
    return g_pmu = true;
}
void disarm() {
    if (g_pmu) { wrmsr(0x38F, 0); wrmsr(0x38D, 0); wrmsr(0x390, 1ull << 33); lapic_perf(0x10000); g_pmu = false; }
    if (g_hpet) { r64(g_hpet_timer) = g_hpet_old; r64(g_hpet + 0x10) = g_hpet_cfg; g_hpet = 0; }
}

struct [[gnu::packed]] Gate { uint16_t lo, cs; uint8_t ist, type; uint16_t mid; uint32_t hi, zero; };
struct [[gnu::packed]] Idtr { uint16_t limit; uint64_t base; };
alignas(16) Gate g_idt[256];
Idtr g_old_idt;

} // namespace

struct Frame { // zeton_watch_trap 推的順序
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error, rip, cs, flags, rsp, ss;
};

extern "C" { // 組合語言在下面
extern const uint8_t zeton_watch_stubs[]; // 每個 16 bytes
__attribute__((sysv_abi)) uint64_t zeton_watch_call(void* fn, uint64_t a, uint64_t b); // fn 是 ms_abi；被打斷回 kStopped
uint64_t zeton_watch_sp = 0; // 不是 0 = 正在 zeton_watch_call 裡

// 回來以後一定回到 zeton_watch_call 的呼叫者
__attribute__((sysv_abi, used)) void zeton_watch_hit(Frame* f) {
    static bool again = false;
    if (again || g_quiet) return; // 畫的時候又出錯：畫面已經不在了，直接往下走
    again = true;
    disarm();
    uint64_t cr2;
    asm volatile("movq %%cr2, %0" : "=r"(cr2));
    Line l;
    if (f->vector == 2) l.s("ExitBootServices did not return, firmware is stuck.  Please take a photo.");
    else l.s("firmware fault ").dec(f->vector).s(" in ExitBootServices, error ").hex(f->error).s(" cr2 ").hex(cr2).s(".  Please take a photo.");
    say(l);
    Line at;
    say(where(at.s("at    "), f->rip));
    Line code;
    code.s("code  ");
    for (int i = -8; i < 12; ++i) {
        const uint8_t b = peek<uint8_t>(f->rip + uint64_t(int64_t(i)));
        if (!i) code.c('>');
        code.c("0123456789abcdef"[b >> 4]).c("0123456789abcdef"[b & 15]).c(' ');
    }
    say(code);
    Line regs;
    say(regs.s("rax ").hex(f->rax).s(" rcx ").hex(f->rcx).s(" rdx ").hex(f->rdx).s(" rbx ").hex(f->rbx).s(" flags ").hex(f->flags));
    int shown = 0; // 堆疊上指進模組的數字：大多是返回位址，偶爾是舊的
    uint64_t last = 0;
    for (uint64_t p = f->rsp & ~7ull; p < zeton_watch_sp && p < f->rsp + 0x3000 && shown < 14; p += 8) {
        const uint64_t v = peek<uint64_t>(p);
        if (v == last || !module_at(v)) continue;
        last = v;
        ++shown;
        Line s;
        say(where(s.s("from  "), v));
    }
    Line go;
    say(go.s("Going on without the firmware in 20 s."));
    const uint64_t t = rdtsc();
    while (rdtsc() - t < 20 * g_hz) asm volatile("pause");
    again = false;
}
}

asm(R"(
    .text
    .balign 16
    .globl zeton_watch_stubs
zeton_watch_stubs:
    .set v, 0
    .rept 32
    .balign 16
    .if (v != 8) && (v != 10) && (v != 11) && (v != 12) && (v != 13) && (v != 14) && (v != 17) && (v != 21) && (v != 29) && (v != 30)
    pushq $0
    .endif
    pushq $v
    jmp zeton_watch_trap
    .set v, v + 1
    .endr
    .balign 16
zeton_watch_trap:
    cmpq $0, zeton_watch_sp(%rip)
    jne 1f
    cmpq $2, (%rsp)
    jne 2f
    addq $16, %rsp          # 已經做完了才來的 NMI：不理
    iretq
2:  cli
    hlt
    jmp 2b
1:  pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    cld
    movq %rsp, %rdi
    movq %rsp, %rbx
    andq $-16, %rsp
    call zeton_watch_hit
    leaq 3f(%rip), %rax     # 用 iretq 離開：NMI 才會再打開
    movq %rax, 136(%rbx)
    movq $2, 152(%rbx)      # 中斷關著
    movq zeton_watch_sp(%rip), %rax
    movq %rax, 160(%rbx)
    leaq 136(%rbx), %rsp
    iretq
3:  movq $-1, %rax
    jmp 4f

    .globl zeton_watch_call
zeton_watch_call:
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rdi, %rax
    movq %rsi, %rcx
    subq $40, %rsp
    movq %rsp, zeton_watch_sp(%rip)
    call *%rax
4:  movq $0, zeton_watch_sp(%rip)
    addq $40, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    ret
)");

void prepare(EFI_BOOT_SERVICES* bs, uint64_t clock_hz) {
    g_hz = clock_hz ? clock_hz : 2000000000;
    UINTN n = 0;
    EFI_HANDLE* h = nullptr;
    if (EFI_ERROR(bs->LocateHandleBuffer(ByProtocol, &kLoadedImageGuid, nullptr, &n, &h)) || !h) return;
    for (UINTN i = 0; i < n && g_mods < kMaxModules; ++i) {
        EFI_LOADED_IMAGE_PROTOCOL* li = nullptr;
        if (EFI_ERROR(bs->HandleProtocol(h[i], &kLoadedImageGuid, reinterpret_cast<void**>(&li))) || !li || !li->ImageBase) continue;
        Module& m = g_mod[g_mods++];
        m.base = reinterpret_cast<uint64_t>(li->ImageBase);
        m.size = li->ImageSize;
        name_module(bs, li, m);
    }
    bs->FreePool(h);
    log().s("watch: ").dec(uint64_t(g_mods)).s(" firmware modules").end();
}

// 設定硬體也可能出錯（這台的計數器和手冊不一樣、位址沒有對映）：出錯就當作沒有這個來源
static EFIAPI EFI_STATUS try_hpet(EFI_HANDLE base, UINTN seconds) { return arm_hpet(reinterpret_cast<uint64_t>(base), unsigned(seconds)) ? 0 : 1; }
static EFIAPI EFI_STATUS try_pmu(EFI_HANDLE, UINTN seconds) { return arm_pmu(unsigned(seconds)) ? 0 : 1; }
static EFIAPI EFI_STATUS try_disarm(EFI_HANDLE, UINTN) { disarm(); return 0; }
static EFI_STATUS quietly(EFI_STATUS(EFIAPI* fn)(EFI_HANDLE, UINTN), uint64_t a, uint64_t b) {
    g_quiet = true;
    const EFI_STATUS st = zeton_watch_call(reinterpret_cast<void*>(fn), a, b);
    g_quiet = false;
    return st;
}

[[maybe_unused]] static EFIAPI EFI_STATUS test_stuck(EFI_HANDLE, UINTN) { for (;;) asm volatile("cli; hlt"); }
[[maybe_unused]] static EFIAPI EFI_STATUS test_fault(EFI_HANDLE, UINTN) { *reinterpret_cast<volatile int*>(0x8000000000000000ull) = 1; return 0; }

EFI_STATUS exit_boot_services(EFI_BOOT_SERVICES* bs, EFI_HANDLE image, UINTN key, uint64_t hpet) {
    uint16_t cs;
    uint64_t flags;
    asm volatile("movw %%cs, %0" : "=r"(cs));
    asm volatile("pushfq; popq %0; cli" : "=r"(flags));
    asm volatile("sidt %0" : "=m"(g_old_idt));
    for (unsigned i = 0; i < 256; ++i) {
        g_idt[i] = {};
        if (i * 16u + 15 <= g_old_idt.limit) g_idt[i] = reinterpret_cast<const Gate*>(g_old_idt.base)[i];
    }
    for (unsigned i = 0; i < 32; ++i) {
        const uint64_t a = reinterpret_cast<uint64_t>(zeton_watch_stubs) + i * 16;
        g_idt[i] = {uint16_t(a), cs, 0, 0x8E, uint16_t(a >> 16), uint32_t(a >> 32), 0};
    }
    const Idtr mine = {sizeof g_idt - 1, reinterpret_cast<uint64_t>(g_idt)};
    asm volatile("lidt %0" ::"m"(mine));
    const bool by_hpet = quietly(try_hpet, hpet, 8) == 0, by_pmu = quietly(try_pmu, 0, 8) == 0;
    g_row = 0;
    Line l;
    splash::note(g_row++, l.s("Watching ExitBootServices for 8 s: HPET ").s(by_hpet ? "yes" : "no").s(", cycle counter ").s(by_pmu ? "yes" : "no").text());
    if (flags & 1 << 9) asm volatile("sti");
    void* fn = reinterpret_cast<void*>(bs->ExitBootServices);
#if defined(ZETON_TEST_EXIT) // 測試用：1 = 卡住、2 = 出錯
    fn = reinterpret_cast<void*>(ZETON_TEST_EXIT == 1 ? test_stuck : test_fault);
#endif
    const EFI_STATUS st = zeton_watch_call(fn, reinterpret_cast<uint64_t>(image), key);
    asm volatile("cli");
    quietly(try_disarm, 0, 0);
    if (EFI_ERROR(st) && st != kStopped) { // 地圖變了：還要再叫韌體，還原
        asm volatile("lidt %0" ::"m"(g_old_idt));
        if (flags & 1 << 9) asm volatile("sti");
    }
    return st;
}

static EFIAPI EFI_STATUS draw(EFI_HANDLE text, UINTN) { splash::note(g_row++, static_cast<const char*>(text)); return 0; }
void note(const char* text) { // 韌體交出來以後畫一行：framebuffer 可能已經沒有對映了，出錯就算了
    quietly(draw, reinterpret_cast<uint64_t>(text), 0);
}

} // namespace uefi::watch
