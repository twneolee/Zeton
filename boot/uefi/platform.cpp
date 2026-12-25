// Zeton UEFI Loader — ACPI／DTB → PlatformInfo（說明見 platform.h）
#include "platform.h"

namespace uefi {
using namespace zeton;

namespace {

uint32_t rd(const uint8_t* p, int n) { // 小端序、不要求對齊（ACPI）
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) v |= uint32_t(p[i]) << (8 * i);
    return v;
}
uint64_t rd64(const uint8_t* p) { return rd(p, 4) | uint64_t(rd(p + 4, 4)) << 32; }

bool sig_is(const uint8_t* p, const char* s, int n) {
    for (int i = 0; i < n; ++i)
        if (p[i] != uint8_t(s[i])) return false;
    return true;
}

void set_console(PlatformInfo& p, ConsoleKind k, uint64_t base, uint32_t irq) {
    if (p.console != ConsoleKind::None) return;
    p.console = k;
    p.console_base = base;
    p.console_irq = irq;
}
void set_irqchip(PlatformInfo& p, IrqChip k, uint64_t a, uint64_t b, uint32_t count = 0, uint64_t c = 0) {
    if (p.irqchip != IrqChip::None) return;
    p.irqchip = k;
    p.irqchip_base[0] = a;
    p.irqchip_base[1] = b;
    p.irqchip_base[2] = c;
    p.irq_count = count;
}

// ==================== ACPI ====================
constexpr uint32_t kMaxTable = 1u << 20; // 我們要的表格都很小；長度比這大就當成壞掉

struct Table {
    const uint8_t* p = nullptr;
    uint32_t len = 0;
    bool has(uint32_t off, uint32_t n) const { return off <= len && n <= len - off; }
};

Table table_at(uint64_t addr) {
    Table t;
    if (!addr) return t;
    auto* p = reinterpret_cast<const uint8_t*>(addr);
    uint32_t len = rd(p + 4, 4);
    if (len < 36 || len > kMaxTable) return t;
    t.p = p;
    t.len = len;
    return t;
}

// 表格沒寫 PLIC context 時的慣例：每顆 hart 兩個，先 M-mode 再 S-mode（QEMU virt、SiFive）
uint64_t usual_context(uint64_t hart) { return hart * 2 + 1; }

void parse_madt(const Table& t, uint32_t arch, uint64_t hart, PlatformInfo& p) {
    if (!t.has(36, 8)) return;
    uint64_t lapic = rd(t.p + 36, 4), ioapic = 0, gicd = 0, gicc = 0, gicr = 0, plic = 0, context = usual_context(hart);
    uint32_t gic_version = 0, plic_irqs = 0;
    for (uint32_t o = 44; t.has(o, 2);) {
        const uint8_t* e = t.p + o;
        uint32_t len = e[1];
        if (len < 2 || !t.has(o, len)) break;
        switch (e[0]) {
        case 1: // I/O APIC：用管 GSI 0 的那顆
            if (len >= 12 && (!ioapic || rd(e + 8, 4) == 0)) ioapic = rd(e + 4, 4);
            break;
        case 5: if (len >= 12) lapic = rd64(e + 4); break;            // Local APIC 位址改成 64 位元
        case 0x0B:                                                     // GICC（每顆 CPU 一筆）
            if (len >= 40 && !gicc) gicc = rd64(e + 32);
            if (len >= 68 && !gicr) gicr = rd64(e + 60);
            break;
        case 0x0C: if (len >= 21) { gicd = rd64(e + 8); gic_version = e[20]; } break;
        case 0x0E: if (len >= 12) gicr = rd64(e + 4); break;           // GICR 區段：優先於 GICC 裡的
        case 0x18: if (len >= 24 && rd64(e + 8) == hart && rd(e + 20, 4)) context = rd(e + 20, 2); break; // RINTC：外部中斷控制器編號
        case 0x1B: if (len >= 36 && !plic) { plic = rd64(e + 24); plic_irqs = rd(e + 12, 2) + 1; } break;
        }
        o += len;
    }
    if (arch == 0 && ioapic) set_irqchip(p, IrqChip::Apic, lapic, ioapic);
    if (arch == 1 && gicd) {
        bool v3 = gic_version >= 3 || (gic_version == 0 && gicr);
        if (v3 && gicr) set_irqchip(p, IrqChip::GicV3, gicd, gicr);
        else if (!v3 && gicc) set_irqchip(p, IrqChip::GicV2, gicd, gicc);
    }
    if (arch == 2 && plic) set_irqchip(p, IrqChip::Plic, plic, 0, plic_irqs, context);
}

void parse_spcr(const Table& t, PlatformInfo& p) {
    if (!t.has(36, 22)) return;
    uint8_t type = t.p[36], space = t.p[40], access = t.p[43], itype = t.p[52];
    uint64_t base = rd64(t.p + 44);
    uint32_t irq = (itype & 0x1A) ? rd(t.p + 54, 4) : (itype & 1) ? t.p[53] : 0;
    if (!base) return;
    if (type == 3 || type == 0x0E) {
        if (space == 0) set_console(p, ConsoleKind::Pl011, base, irq);
    } else if (type == 0 || type == 1 || type == 0x12) {
        if (space == 1) set_console(p, ConsoleKind::Pc16550, base, irq);
        else if (space == 0 && access <= 1) set_console(p, ConsoleKind::Mmio16550, base, irq); // 暫存器間隔 4 bytes 的不支援
    }
}

// ==================== DTB ====================
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

struct Fdt {
    const uint8_t *st, *str;
    uint32_t st_len, str_len;
};

bool fdt_open(uint64_t addr, Fdt& f) {
    if (!addr || (addr & 3)) return false;
    auto* p = reinterpret_cast<const uint8_t*>(addr);
    if (be32(p) != 0xD00DFEED) return false;
    uint32_t total = be32(p + 4), so = be32(p + 8), no = be32(p + 12), nl = be32(p + 32), sl = be32(p + 36);
    if (total < 40 || total > (64u << 20) || be32(p + 20) < 16) return false;
    if (so > total || sl > total - so || no > total || nl > total - no || (so & 3)) return false;
    f = {p + so, p + no, sl, nl};
    return true;
}

struct Prop {
    const uint8_t* p = nullptr;
    uint32_t len = 0;
    uint32_t cell(uint32_t i) const { return (i + 1) * 4 <= len ? be32(p + i * 4) : 0; }
    uint32_t cells() const { return len / 4; }
};

bool prop_has(const Prop& v, const char* want) { // 字串清單（compatible）
    uint32_t i = 0;
    while (i < v.len) {
        uint32_t k = 0;
        bool eq = true;
        for (; i + k < v.len && v.p[i + k]; ++k)
            if (!want[k] || uint8_t(want[k]) != v.p[i + k]) { eq = false; while (i + k < v.len && v.p[i + k]) ++k; break; }
        if (eq && k && !want[k]) return true;
        i += k + 1;
    }
    return false;
}

constexpr int kMaxDepth = 16;
struct Node {
    Prop compatible, reg, interrupts, status, reg_shift, ndev, phandle, ext;
    uint32_t acells = 2, scells = 1; // 給子節點用的
    uint16_t path_len = 0;           // 這個節點的路徑長度
};

struct DtScan {
    Fdt f;
    uint32_t arch;
    PlatformInfo* out;
    uint64_t hart = 0;               // 開機的那顆
    uint32_t hart_intc = 0;          // 它的中斷控制器節點的 phandle
    Prop plic_ext;                   // PLIC 的 interrupts-extended：第 i 組 = context i
    bool plic_here = false;
    char want[128] = {};             // stdout-path（展開別名、去掉 ':' 後面的參數）
    char path[256] = {};
    Node n[kMaxDepth];
    PlatformInfo first{};            // 第一個認得的主控台；stdout-path 沒指到能用的時候用它
    PlatformInfo chosen{};

    // 走一遍整棵樹：fn(深度, 名稱, 內容) 收到每個屬性；done(深度) 在節點結束時
    template <class P, class D> bool walk(P&& on_prop, D&& on_end) {
        int depth = -1;
        uint32_t o = 0;
        while (o + 4 <= f.st_len) {
            uint32_t tok = be32(f.st + o);
            o += 4;
            if (tok == 1) { // BEGIN_NODE
                if (++depth >= kMaxDepth) return false;
                uint32_t e = o;
                while (e < f.st_len && f.st[e]) ++e;
                if (e >= f.st_len) return false;
                Node& c = n[depth];
                c = Node{};
                uint32_t base = depth ? n[depth - 1].path_len : 0, l = base;
                if (depth) {
                    if (l + 1 + (e - o) >= sizeof(path)) return false;
                    path[l++] = '/';
                    for (uint32_t i = o; i < e; ++i) path[l++] = char(f.st[i]);
                }
                path[l] = 0;
                c.path_len = uint16_t(l);
                o = (e + 4) & ~3u;
            } else if (tok == 2) { // END_NODE
                if (depth < 0) return false;
                path[n[depth].path_len] = 0;
                on_end(depth);
                --depth;
                path[depth >= 0 ? n[depth].path_len : 0] = 0;
            } else if (tok == 3) { // PROP
                if (depth < 0 || o + 8 > f.st_len) return false;
                uint32_t len = be32(f.st + o), name = be32(f.st + o + 4);
                o += 8;
                if (len > f.st_len - o || name >= f.str_len) return false;
                uint32_t e = name;
                while (e < f.str_len && f.str[e]) ++e;
                if (e >= f.str_len) return false;
                on_prop(depth, reinterpret_cast<const char*>(f.str + name), Prop{f.st + o, len});
                o += (len + 3) & ~3u;
            } else if (tok == 9) return depth < 0;
            else if (tok != 4) return false;
        }
        return false;
    }

    static bool eq(const char* a, const char* b) {
        while (*a && *a == *b) ++a, ++b;
        return *a == *b;
    }
    static void copy(char* d, uint32_t cap, const Prop& v) { // 到 NUL 或 ':' 為止
        uint32_t i = 0;
        for (; i + 1 < cap && i < v.len && v.p[i] && v.p[i] != ':'; ++i) d[i] = char(v.p[i]);
        d[i] = 0;
    }

    uint64_t reg_addr(int d, uint32_t index) const { // 第 index 組 reg 的位址（沒有轉換 ranges：virt 平台都是恆等）
        if (d < 1) return 0;
        uint32_t a = n[d - 1].acells, s = n[d - 1].scells, i = index * (a + s);
        const Prop& r = n[d].reg;
        if (a < 1 || a > 2 || s > 2 || i + a > r.cells()) return 0;
        return a == 2 ? uint64_t(r.cell(i)) << 32 | r.cell(i + 1) : r.cell(i);
    }
    uint32_t irq(int d) const {
        const Prop& v = n[d].interrupts;
        if (arch == 1) return v.cells() >= 2 ? v.cell(1) + (v.cell(0) == 1 ? 16u : 32u) : 0; // GIC：SPI／PPI → INTID
        return v.cell(0);
    }

    void node_end(int d) {
        const Node& c = n[d];
        if (!c.compatible.len) return;
        if (arch == 2 && d == 3 && prop_has(c.compatible, "riscv,cpu-intc")) { // /cpus/cpu@N/interrupt-controller
            const Prop& r = n[2].reg;
            uint64_t id = r.cells() >= 2 ? uint64_t(r.cell(0)) << 32 | r.cell(1) : r.cell(0);
            if (id == hart) hart_intc = c.phandle.cell(0);
        }
        if (c.status.len && !prop_has(c.status, "okay") && !prop_has(c.status, "ok")) return;
        ConsoleKind k = ConsoleKind::None;
        if (prop_has(c.compatible, "arm,pl011")) k = ConsoleKind::Pl011;
        else if ((prop_has(c.compatible, "ns16550a") || prop_has(c.compatible, "ns16550")) && c.reg_shift.cell(0) == 0) k = ConsoleKind::Mmio16550;
        if (uint64_t base = k == ConsoleKind::None ? 0 : reg_addr(d, 0)) {
            set_console(first, k, base, irq(d));
            if (want[0] && eq(path, want)) set_console(chosen, k, base, irq(d));
        }
        if (arch == 1 && prop_has(c.compatible, "arm,gic-v3") && reg_addr(d, 1)) set_irqchip(*out, IrqChip::GicV3, reg_addr(d, 0), reg_addr(d, 1));
        if (arch == 1 && (prop_has(c.compatible, "arm,cortex-a15-gic") || prop_has(c.compatible, "arm,gic-400")) && reg_addr(d, 1))
            set_irqchip(*out, IrqChip::GicV2, reg_addr(d, 0), reg_addr(d, 1));
        if (arch == 1 && !out->timer_irq && (prop_has(c.compatible, "arm,armv8-timer") || prop_has(c.compatible, "arm,armv7-timer")) &&
            c.interrupts.cells() >= 9)
            out->timer_irq = c.interrupts.cell(7) + (c.interrupts.cell(6) == 1 ? 16u : 32u); // 第三組 = 虛擬計時器
        if (arch == 2 && (prop_has(c.compatible, "riscv,plic0") || prop_has(c.compatible, "sifive,plic-1.0.0")) && reg_addr(d, 0) && out->irqchip == IrqChip::None) {
            set_irqchip(*out, IrqChip::Plic, reg_addr(d, 0), 0, c.ndev.cell(0) + 1, usual_context(hart));
            plic_ext = c.ext;
            plic_here = true;
        }
    }

    bool run() {
        // 第一遍：stdout-path；是別名（沒有 '/' 開頭）就再走一遍 /aliases
        if (!walk([&](int d, const char* name, const Prop& v) { if (d == 1 && eq(path, "/chosen") && eq(name, "stdout-path")) copy(want, sizeof(want), v); },
                  [](int) {}))
            return false;
        if (want[0] && want[0] != '/') {
            char alias[128];
            for (uint32_t i = 0; i < sizeof(alias); ++i) alias[i] = want[i];
            want[0] = 0;
            walk([&](int d, const char* name, const Prop& v) { if (d == 1 && eq(path, "/aliases") && eq(name, alias)) copy(want, sizeof(want), v); }, [](int) {});
        }
        walk(
            [&](int d, const char* name, const Prop& v) {
                Node& c = n[d];
                if (eq(name, "compatible")) c.compatible = v;
                else if (eq(name, "reg")) c.reg = v;
                else if (eq(name, "interrupts")) c.interrupts = v;
                else if (eq(name, "status")) c.status = v;
                else if (eq(name, "reg-shift")) c.reg_shift = v;
                else if (eq(name, "riscv,ndev")) c.ndev = v;
                else if (eq(name, "phandle")) c.phandle = v;
                else if (eq(name, "interrupts-extended")) c.ext = v;
                else if (eq(name, "#address-cells")) c.acells = v.cell(0);
                else if (eq(name, "#size-cells")) c.scells = v.cell(0);
                else if (arch == 2 && !out->clock_hz && eq(name, "timebase-frequency"))
                    out->clock_hz = v.len == 8 ? uint64_t(v.cell(0)) << 32 | v.cell(1) : v.cell(0);
            },
            [&](int d) { node_end(d); });
        for (uint32_t i = 0; plic_here && hart_intc && 2 * i + 1 < plic_ext.cells(); ++i)
            if (plic_ext.cell(2 * i) == hart_intc && plic_ext.cell(2 * i + 1) == 9) out->irqchip_base[2] = i; // 9 = S-mode 外部中斷
        const PlatformInfo& c = chosen.console != ConsoleKind::None ? chosen : first;
        if (c.console != ConsoleKind::None) set_console(*out, c.console, c.console_base, c.console_irq);
        return true;
    }
};

} // namespace

template <class F> static bool each_acpi_table(uint64_t rsdp, F&& f) {
    if (!rsdp) return false;
    auto* r = reinterpret_cast<const uint8_t*>(rsdp);
    if (!sig_is(r, "RSD PTR ", 8)) return false;
    uint8_t sum = 0;
    for (int i = 0; i < 20; ++i) sum = uint8_t(sum + r[i]);
    if (sum) return false;
    bool x = r[15] >= 2 && rd64(r + 24);
    Table root = table_at(x ? rd64(r + 24) : rd(r + 16, 4));
    if (!root.p || !sig_is(root.p, x ? "XSDT" : "RSDT", 4)) return false;
    uint32_t w = x ? 8 : 4;
    for (uint32_t o = 36; root.has(o, w); o += w) {
        Table t = table_at(x ? rd64(root.p + o) : rd(root.p + o, 4));
        if (t.p) f(t);
    }
    return true;
}

bool platform_from_acpi(uint64_t rsdp, uint32_t arch, PlatformInfo& p, uint64_t hart) {
    return each_acpi_table(rsdp, [&](const Table& t) {
        if (sig_is(t.p, "APIC", 4)) parse_madt(t, arch, hart, p);
        else if (sig_is(t.p, "SPCR", 4)) parse_spcr(t, p);
        else if (arch == 1 && sig_is(t.p, "GTDT", 4) && t.has(64, 4) && !p.timer_irq) p.timer_irq = rd(t.p + 64, 4); // 虛擬 EL1 計時器
        else if (arch == 2 && sig_is(t.p, "RHCT", 4) && t.has(40, 8) && !p.clock_hz) p.clock_hz = rd64(t.p + 40);
    });
}

uint32_t acpi_pm_timer(uint64_t rsdp) { // FADT 的 X_PM_TMR_BLK（要在 I/O 空間），沒有就看舊欄位 PM_TMR_BLK
    uint32_t port = 0;
    each_acpi_table(rsdp, [&](const Table& t) {
        if (!sig_is(t.p, "FACP", 4) || !t.has(76, 4)) return;
        port = rd(t.p + 76, 4);
        if (t.has(208, 12) && rd64(t.p + 212)) port = t.p[208] == 1 && rd64(t.p + 212) < 0x10000 ? uint32_t(rd64(t.p + 212)) : 0;
    });
    return port;
}

uint64_t acpi_hpet(uint64_t rsdp) { // HPET 表：位址欄位在記憶體空間
    uint64_t base = 0;
    each_acpi_table(rsdp, [&](const auto& t) {
        if (sig_is(t.p, "HPET", 4) && t.has(40, 12) && t.p[40] == 0) base = rd64(t.p + 44);
    });
    return base;
}

bool platform_from_dtb(uint64_t dtb, uint32_t arch, PlatformInfo& p, uint64_t hart) {
    static DtScan s; // 有點大，不放堆疊（UEFI 堆疊只保證 128 KB）
    s = DtScan{};
    if (!fdt_open(dtb, s.f)) return false;
    s.arch = arch;
    s.hart = hart;
    s.out = &p;
    return s.run();
}

const char* console_name(ConsoleKind k) {
    static const char* const n[] = {"none", "16550 (port)", "16550", "PL011", "SBI"};
    return uint32_t(k) < 5 ? n[uint32_t(k)] : "?";
}
const char* irqchip_name(IrqChip k) {
    static const char* const n[] = {"none", "APIC", "GICv2", "GICv3", "PLIC"};
    return uint32_t(k) < 5 ? n[uint32_t(k)] : "?";
}

} // namespace uefi
