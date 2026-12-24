// platform.cpp 的主機端測試：自己組 ACPI 表格、DTB，檢查解析結果；再隨機弄壞，由 ASan／UBSan 抓越界。
#include "../../platform.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
using namespace zeton;
using Bytes = std::vector<uint8_t>;

static int fails;
#define CHECK(c) do { if (!(c)) { std::printf("失敗 %s:%d：%s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static void w(Bytes& b, size_t off, uint64_t v, int n) { if (b.size() < off + n) b.resize(off + n); for (int i = 0; i < n; ++i) b[off + i] = uint8_t(v >> (8 * i)); }
static uint64_t addr(const Bytes& b) { return reinterpret_cast<uint64_t>(b.data()); }

// ---------- ACPI ----------
static Bytes table(const char* sig, Bytes body) {
    Bytes t(36);
    std::memcpy(t.data(), sig, 4);
    t.insert(t.end(), body.begin(), body.end());
    w(t, 4, t.size(), 4);
    return t;
}
static Bytes entry(uint8_t type, uint8_t len) { Bytes e(len); e[0] = type; e[1] = len; return e; }
static Bytes join(std::initializer_list<Bytes> l) { Bytes r; for (auto& b : l) r.insert(r.end(), b.begin(), b.end()); return r; }
struct Acpi {
    std::vector<std::unique_ptr<Bytes>> t;
    Bytes root, rsdp;
    Acpi(bool xsdt, std::initializer_list<Bytes> l) {
        for (auto& b : l) t.push_back(std::make_unique<Bytes>(b));
        Bytes ptrs;
        for (auto& b : t) w(ptrs, ptrs.size(), addr(*b), 8);
        root = table("XSDT", ptrs);
        rsdp.resize(36);
        std::memcpy(rsdp.data(), "RSD PTR ", 8);
        rsdp[15] = xsdt ? 2 : 0;
        w(rsdp, 24, addr(root), 8);
        fix();
    }
    void fix() { rsdp[8] = 0; uint8_t s = 0; for (int i = 0; i < 20; ++i) s = uint8_t(s + rsdp[i]); rsdp[8] = uint8_t(-s); }
};
static Bytes spcr(uint8_t type, uint8_t space, uint64_t base, uint8_t itype, uint8_t pic, uint32_t gsi, uint8_t access = 1) {
    Bytes b(44);
    b[0] = type; b[4] = space; b[7] = access;
    w(b, 8, base, 8); b[16] = itype; b[17] = pic; w(b, 18, gsi, 4);
    return table("SPCR", b);
}

static void test_pm_timer() { // FADT：新舊欄位、不在 I/O 空間、太短
    auto port = [](size_t len, uint32_t old, int space, uint64_t x) {
        Bytes b(len);
        if (len >= 44) w(b, 40, old, 4);
        if (len >= 184) { b[172] = uint8_t(space); w(b, 176, x, 8); }
        Acpi a(true, {table("FACP", b)});
        return loader::acpi_pm_timer(addr(a.rsdp));
    };
    CHECK(port(80, 0x408, 0, 0) == 0x408 && port(208, 0x408, 1, 0) == 0x408 && port(208, 0x408, 1, 0x1808) == 0x1808);
    CHECK(port(208, 0x408, 0, 0xFED00000) == 0 && port(20, 0, 0, 0) == 0 && loader::acpi_pm_timer(0) == 0);
}

static void test_acpi() {
    test_pm_timer();
    { // x86：LAPIC 位址覆寫、三顆 I/O APIC（要管 GSI 0 的那顆，不管排第幾）、SPCR 是 COM2
        Bytes io1 = entry(1, 12), io2 = entry(1, 12), io0 = entry(1, 12), lx = entry(5, 12), cpu = entry(0, 8);
        w(io1, 4, 0xFEC10000, 4); w(io1, 8, 24, 4); w(io2, 4, 0xFEC20000, 4); w(io2, 8, 48, 4); w(io0, 4, 0xFEC00000, 4); w(lx, 4, 0x1FEE00000ull, 8);
        Bytes hd(8); w(hd, 0, 0xFEE00000, 4);
        Acpi a(true, {table("FACP", Bytes(100)), table("APIC", join({hd, cpu, io1, io0, io2, lx})), spcr(0, 1, 0x2F8, 1, 3, 0)});
        PlatformInfo p{};
        CHECK(loader::platform_from_acpi(addr(a.rsdp), 0, p));
        CHECK(p.irqchip == IrqChip::Apic && p.irqchip_base[0] == 0x1FEE00000ull && p.irqchip_base[1] == 0xFEC00000);
        CHECK(p.console == ConsoleKind::Pc16550 && p.console_base == 0x2F8 && p.console_irq == 3);
        PlatformInfo q{};
        a.rsdp[9] ^= 1; // 檢查碼錯
        CHECK(!loader::platform_from_acpi(addr(a.rsdp), 0, q) && q.irqchip == IrqChip::None);
    }
    auto arm = [](uint8_t ver, bool gicr) {
        Bytes d = entry(0x0C, 24), c = entry(0x0B, 80), r = entry(0x0E, 16), hd(8);
        w(d, 8, 0x8000000, 8); d[20] = ver; w(c, 32, 0x8010000, 8); w(r, 4, 0x80A0000, 8);
        Bytes gt(60); w(gt, 28, 27, 4);
        return Acpi(true, {table("APIC", gicr ? join({hd, d, c, r}) : join({hd, d, c})), table("GTDT", gt), spcr(3, 0, 0x9000000, 8, 0, 33, 3)});
    };
    for (int v : {0, 3}) {
        Acpi a = arm(uint8_t(v), true); PlatformInfo p{};
        CHECK(loader::platform_from_acpi(addr(a.rsdp), 1, p));
        CHECK(p.irqchip == IrqChip::GicV3 && p.irqchip_base[0] == 0x8000000 && p.irqchip_base[1] == 0x80A0000);
        CHECK(p.console == ConsoleKind::Pl011 && p.console_base == 0x9000000 && p.console_irq == 33 && p.timer_irq == 27);
    }
    for (int v : {0, 2}) {
        Acpi a = arm(uint8_t(v), false); PlatformInfo p{};
        loader::platform_from_acpi(addr(a.rsdp), 1, p);
        CHECK(p.irqchip == IrqChip::GicV2 && p.irqchip_base[1] == 0x8010000);
    }
    { // RISC-V：RHCT 的 timebase、PLIC；間隔 4 bytes 的 UART 不收
        Bytes pl = entry(0x1B, 36), hd(8), rh(20);
        w(pl, 12, 95, 2); w(pl, 24, 0xC000000, 8); w(rh, 4, 10000000, 8);
        Acpi a(true, {table("APIC", join({hd, pl})), table("RHCT", rh), spcr(0x12, 0, 0x10000000, 16, 0, 10, 3)});
        PlatformInfo p{};
        CHECK(loader::platform_from_acpi(addr(a.rsdp), 2, p));
        CHECK(p.irqchip == IrqChip::Plic && p.irqchip_base[0] == 0xC000000 && p.irq_count == 96 && p.clock_hz == 10000000);
        CHECK(p.console == ConsoleKind::None && p.irqchip_base[2] == 1); // 沒寫 context：照慣例
        // RINTC 寫了 context：用開機那顆（hart 5）的
        Bytes c4 = entry(0x18, 36), c5 = entry(0x18, 36);
        w(c4, 8, 4, 8); w(c4, 20, 8, 4); w(c5, 8, 5, 8); w(c5, 20, 0x0000000A, 4);
        Acpi b(true, {table("APIC", join({hd, c4, c5, pl}))});
        PlatformInfo q{}, z{};
        loader::platform_from_acpi(addr(b.rsdp), 2, q, 5);
        loader::platform_from_acpi(addr(b.rsdp), 2, z, 9);
        CHECK(q.irqchip_base[2] == 10 && z.irqchip_base[2] == 19);
    }
    CHECK([] { PlatformInfo p{}; return !loader::platform_from_acpi(0, 0, p) && !loader::platform_from_dtb(0, 1, p); }());
}

// ---------- DTB ----------
struct Dt {
    Bytes st, str;
    static void be(Bytes& b, uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i))); }
    void pad() { while (st.size() & 3) st.push_back(0); }
    Dt& node(const char* n) { be(st, 1); st.insert(st.end(), n, n + std::strlen(n) + 1); pad(); return *this; }
    Dt& end() { be(st, 2); return *this; }
    Dt& raw(const char* n, const void* d, size_t len) {
        be(st, 3); be(st, uint32_t(len)); be(st, uint32_t(str.size()));
        str.insert(str.end(), n, n + std::strlen(n) + 1);
        auto* p = static_cast<const uint8_t*>(d);
        st.insert(st.end(), p, p + len); pad();
        return *this;
    }
    Dt& s(const char* n, const std::string& v) { return raw(n, v.c_str(), v.size() + 1); }
    Dt& c(const char* n, std::initializer_list<uint32_t> v) { Bytes b; for (auto x : v) be(b, x); return raw(n, b.data(), b.size()); }
    std::unique_ptr<uint8_t[]> blob(size_t& len) { // 剛好那麼大的 heap 區塊：讀過頭 ASan 會抓到
        Bytes t = st; be(t, 9);
        Bytes h; uint32_t so = 56, no = uint32_t(so + t.size()), tot = uint32_t(no + str.size());
        for (uint32_t v : {0xD00DFEEDu, tot, so, no, 40u, 17u, 16u, 0u, uint32_t(str.size()), uint32_t(t.size())}) be(h, v);
        h.resize(56);
        h.insert(h.end(), t.begin(), t.end()); h.insert(h.end(), str.begin(), str.end());
        len = h.size();
        auto p = std::make_unique<uint8_t[]>(len);
        std::memcpy(p.get(), h.data(), len);
        return p;
    }
};
static uint64_t ad(const std::unique_ptr<uint8_t[]>& p) { return reinterpret_cast<uint64_t>(p.get()); }

static Dt arm_dt(const char* stdout_path, bool v3) {
    Dt d;
    d.node("").c("#address-cells", {2}).c("#size-cells", {2});
    d.node("pl011@9040000").s("compatible", std::string("arm,pl011\0arm,primecell", 23)).c("reg", {0, 0x9040000, 0, 0x1000}).c("interrupts", {0, 8, 4}).end();
    d.node("off@1").s("compatible", "arm,pl011").s("status", "disabled").c("reg", {0, 1, 0, 1}).end();
    d.node("pl011@9000000").s("compatible", std::string("arm,pl011\0arm,primecell", 23)).c("reg", {0, 0x9000000, 0, 0x1000}).c("interrupts", {0, 1, 4}).end();
    d.node("intc@8000000").s("compatible", v3 ? "arm,gic-v3" : "arm,cortex-a15-gic").c("reg", {0, 0x8000000, 0, 0x10000, 0, v3 ? 0x80A0000u : 0x8010000u, 0, 0x10000})
        .node("its@8080000").s("compatible", "arm,gic-v3-its").c("reg", {0, 0x8080000, 0, 0x20000}).end().end();
    d.node("timer").s("compatible", std::string("arm,armv8-timer\0arm,armv7-timer", 31)).c("interrupts", {1, 13, 4, 1, 14, 4, 1, 11, 4, 1, 10, 4}).end();
    d.node("aliases").s("serial0", "/pl011@9000000").end();
    if (stdout_path) d.node("chosen").s("stdout-path", stdout_path).end();
    return d.end(), d;
}
static Dt rv_dt() {
    Dt d;
    d.node("").c("#address-cells", {2}).c("#size-cells", {2});
    d.node("chosen").s("stdout-path", "/soc/serial@10000000:115200n8").end();
    d.node("cpus").c("#address-cells", {1}).c("#size-cells", {0}).c("timebase-frequency", {10000000}).node("cpu@0").c("reg", {0}).s("compatible", "riscv").end().end();
    d.node("soc").c("#address-cells", {2}).c("#size-cells", {2});
    d.node("serial@20000000").s("compatible", std::string("snps,dw-apb-uart\0ns16550a", 25)).c("reg-shift", {2}).c("reg", {0, 0x20000000, 0, 0x100}).end();
    d.node("serial@10000000").s("compatible", "ns16550a").c("reg", {0, 0x10000000, 0, 0x100}).c("interrupts", {10}).end();
    d.node("plic@c000000").s("compatible", std::string("sifive,plic-1.0.0\0riscv,plic0", 29)).c("reg", {0, 0xC000000, 0, 0x600000}).c("riscv,ndev", {95}).end();
    d.end().end();
    return d;
}

static void test_dtb() {
    size_t n;
    for (const char* path : {"/pl011@9000000", "serial0:115200n8"}) {
        auto b = arm_dt(path, true).blob(n);
        PlatformInfo p{};
        CHECK(loader::platform_from_dtb(ad(b), 1, p));
        CHECK(p.console == ConsoleKind::Pl011 && p.console_base == 0x9000000 && p.console_irq == 33);
        CHECK(p.irqchip == IrqChip::GicV3 && p.irqchip_base[0] == 0x8000000 && p.irqchip_base[1] == 0x80A0000 && p.timer_irq == 27);
    }
    for (const char* path : {static_cast<const char*>(nullptr), "/nothing", "serial9"}) { // 沒指定、指到不存在的：用第一個
        auto b = arm_dt(path, false).blob(n);
        PlatformInfo p{};
        CHECK(loader::platform_from_dtb(ad(b), 1, p) && p.console_base == 0x9040000 && p.console_irq == 40);
        CHECK(p.irqchip == IrqChip::GicV2 && p.irqchip_base[1] == 0x8010000);
    }
    { // 屬性長度超出 struct 區塊：整份不收，不能讀過頭
        Dt d;
        d.node("").node("chosen").s("stdout-path", std::string(8, 'x'));
        d.st[d.st.size() - 20 + 2] = 1; // 長度 9 → 0x109
        auto b = d.blob(n);
        PlatformInfo p{};
        CHECK(!loader::platform_from_dtb(ad(b), 1, p));
    }
    {
        auto b = rv_dt().blob(n);
        PlatformInfo p{};
        CHECK(loader::platform_from_dtb(ad(b), 2, p));
        CHECK(p.console == ConsoleKind::Mmio16550 && p.console_base == 0x10000000 && p.console_irq == 10);
        CHECK(p.irqchip == IrqChip::Plic && p.irqchip_base[0] == 0xC000000 && p.irq_count == 96 && p.clock_hz == 10000000);
        PlatformInfo q{}; // 已經有的不蓋掉
        q.console = ConsoleKind::Pl011; q.console_base = 7; q.clock_hz = 5;
        loader::platform_from_dtb(ad(b), 2, q);
        CHECK(q.console_base == 7 && q.clock_hz == 5 && q.irqchip == IrqChip::Plic);
        CHECK(p.irqchip_base[2] == 1);
    }
    for (bool plic_first : {false, true}) { // PLIC context：hart 0 只有 M-mode（像 SiFive U74），開機的是 hart 2
        Dt d;
        auto plic = [&] { d.node("plic@c000000").s("compatible", "riscv,plic0").c("reg", {0, 0xC000000, 0, 0x600000}).c("riscv,ndev", {95}).c("interrupts-extended", {7, 11, 8, 11, 8, 9, 9, 11, 9, 9}).end(); };
        d.node("").c("#address-cells", {2}).c("#size-cells", {2});
        if (plic_first) plic();
        d.node("cpus").c("#address-cells", {1}).c("#size-cells", {0});
        for (uint32_t h = 0; h < 3; ++h) {
            char nm[] = "cpu@0"; nm[4] = char('0' + h);
            d.node(nm).c("reg", {h}).s("compatible", "riscv").node("interrupt-controller").s("compatible", "riscv,cpu-intc").c("phandle", {7 + h}).end().end();
        }
        d.end();
        if (!plic_first) plic();
        d.end();
        auto b = d.blob(n);
        PlatformInfo p{}, q{};
        CHECK(loader::platform_from_dtb(ad(b), 2, p, 2) && p.irqchip_base[2] == 4);
        CHECK(loader::platform_from_dtb(ad(b), 2, q, 1) && q.irqchip_base[2] == 2);
    }
}

// ---------- 弄壞 ----------
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static void damage(uint8_t* p, size_t n, size_t keep_lo, size_t keep_hi) { // [keep_lo, keep_hi) 是總長度，韌體說多長就信它，不動
    for (int k = int(rnd() % 6) + 1; k--;) {
        size_t o = rnd() % n;
        if (o >= keep_lo && o < keep_hi) continue;
        switch (rnd() % 4) { case 0: p[o] = 0; break; case 1: p[o] = 0xFF; break; case 2: p[o] ^= uint8_t(1u << (rnd() % 8)); break; default: p[o] = uint8_t(rnd()); }
    }
}
static void test_fuzz() {
    for (int i = 0; i < 60000; ++i) {
        size_t n;
        uint32_t arch = i & 1 ? 1 : 2;
        auto b = (arch == 1 ? arm_dt(i & 2 ? "serial0" : "/pl011@9000000", i & 4) : rv_dt()).blob(n);
        damage(b.get(), n, 4, 8);
        PlatformInfo p{};
        loader::platform_from_dtb(ad(b), arch, p);
    }
    for (int i = 0; i < 60000; ++i) {
        Bytes hd(8), pl = entry(0x1B, 36), gd = entry(0x0C, 24), gc = entry(0x0B, 80), io = entry(1, 12);
        Bytes m = table("APIC", join({hd, io, gd, gc, pl})), s = spcr(3, 0, 0x9000000, 8, 0, 33), g = table("GTDT", Bytes(60)), r = table("RHCT", Bytes(20));
        for (Bytes* t : {&m, &s, &g, &r}) {
            damage(t->data(), t->size(), 4, 8);
            if (rnd() % 4 == 0) { t->resize(36 + rnd() % (t->size() - 35)); w(*t, 4, t->size(), 4); t->shrink_to_fit(); } // 截短
        }
        Acpi a(true, {m, s, g, r});
        PlatformInfo p{};
        loader::platform_from_acpi(addr(a.rsdp), uint32_t(i % 3), p);
    }
}

int main() {
    test_acpi();
    test_dtb();
    test_fuzz();
    if (fails) return 1;
    std::printf("platform：ACPI、DTB 解析與 12 萬份壞表格都通過\n");
}
