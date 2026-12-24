// class gdb：z-gdb.scxml，和一個 gdb 的連線（GDB Remote Serial Protocol，階段二 §5.3）。一次看一支服務
//
// 符號由開發機的 gdb 自己讀 ELF，這裡只回答暫存器、記憶體、中斷點。停住、繼續、走一步變成 event 進圖；
// 其他封包不經過圖（一秒可能上千個）。封包內容都來自外面：長度、數字、位址每一個都要檢查
#include "debugd.h"

ZT_CHART("z-gdb.scxml")
gdb g_gdb;
ZT_OBJECT(gdb, g_gdb)

namespace {
// gdb 的暫存器順序比我們多幾個：x86 的 cs ss ds es fs gs（使用者程式都一樣，回 0）
#if defined(__x86_64__)
constexpr int kAll = 24;
constexpr int width(int r) { return r < 17 ? 8 : 4; }
#elif defined(__aarch64__)
constexpr int kAll = target::kRegs;
constexpr int width(int r) { return r < 33 ? 8 : 4; }
#else
constexpr int kAll = target::kRegs;
constexpr int width(int) { return 8; }
#endif
constexpr char kHex[] = "0123456789abcdef";
int nibble(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
bool starts(const char* s, const char* with) { while (*with) if (*s++ != *with++) return false; return true; }
struct Reader { // 從封包讀數字；讀不到就 ok = false
    const char* p;
    bool ok = true;
    uint64_t num() {
        uint64_t v = 0;
        int n = 0;
        for (int d; (d = nibble(*p)) >= 0; ++p, ++n) v = v << 4 | unsigned(d);
        if (!n || n > 16) ok = false;
        return v;
    }
    void skip(char c) { if (*p == c) ++p; else ok = false; }
    uint8_t byte() {
        const int a = nibble(*p), b = a < 0 ? -1 : nibble(p[1]);
        if (b < 0) { ok = false; return 0; }
        p += 2;
        return uint8_t(a << 4 | b);
    }
};

} // namespace

void gdb::begin(uint32_t service) {
    id = service;
    where = 0;
    escapes = 0;
    no_ack = waiting = failed = false;
    session = -1; // 開了以後由它第一次 <send> 知道
}
void gdb::add_byte(uint8_t v) { if (n + 2 <= kMax) { out[n++] = kHex[v >> 4]; out[n++] = kHex[v & 15]; } }
void gdb::send() {
    uint8_t s = 0;
    tx('$');
    for (uint32_t i = 0; i < n; ++i) { tx(out[i]); s = uint8_t(s + uint8_t(out[i])); }
    tx('#'); tx(kHex[s >> 4]); tx(kHex[s & 15]);
}
void gdb::say(const char* text) { // 只有 gdb 在等我們停下來時才能送
    if (!waiting) return;
    n = 0;
    add("O");
    while (*text) add_byte(uint8_t(*text++));
    send();
}
void gdb::say_stopped() {
    const auto k = it().kind;
    n = 0;
    add("T");
    add_byte(k == abi::FaultKind::Break ? 5 : k == abi::FaultKind::Illegal ? 4 : k == abi::FaultKind::Arith || k == abi::FaultKind::Fpu ? 8 : k == abi::FaultKind::Page ? 11 : 2); // SIGTRAP、SIGILL、SIGFPE、SIGSEGV、SIGINT
    add("thread:1;");
    send();
    waiting = false;
}
void gdb::halted() {
    escapes = 0;
    if (waiting) say_stopped(); // 剛連上時 gdb 會自己問（?）
}
void gdb::session_on_target_gone() {
    if (waiting) reply("X09"); // 程式結束了
    waiting = false;
}

void gdb::monitor(const char* hex) { // qRcmd：內容是 16 進位的字
    char cmd[32];
    uint32_t k = 0;
    Reader r{hex};
    while (*r.p && r.ok && k < sizeof cmd - 1) cmd[k++] = char(r.byte());
    cmd[r.ok ? k : 0] = 0;
    Text t;
    if (eq(cmd, "state")) {
        const auto& s = status(id);
        char state[64], event[48];
        for (int i = 0; i < 64; ++i) { const char c = s.state[i]; state[i] = c >= ' ' && c < 127 ? c : 0; }
        for (int i = 0; i < 48; ++i) { const char c = s.event[i]; event[i] = c >= ' ' && c < 127 ? c : 0; }
        state[63] = event[47] = 0;
        t.s(dir().e[id].name).s(": state ").s(state).s(", event ").s(event[0] ? event : "-").s("\n");
    } else t.s("commands: state\n");
    n = 0;
    for (uint32_t i = 0; i < t.n; ++i) add_byte(uint8_t(t.b[i]));
    send();
}

void gdb::packet() {
    const char* p = in;
    Reader r{in + 1};
    const char c = in[0];
    target& t = it();
    const bool stopped = zt::in(session, "halted") && t.halted_now();
    if (starts(p, "qSupported")) return reply("PacketSize=400;QStartNoAckMode+;vContSupported+");
    if (eq(p, "QStartNoAckMode")) { reply("OK"); no_ack = true; return; }
    if (eq(p, "qAttached")) return reply("1");
    if (eq(p, "qC")) return reply("QC1");
    if (eq(p, "qfThreadInfo")) return reply("m1");
    if (eq(p, "qsThreadInfo")) return reply("l");
    if (starts(p, "qRcmd,")) return monitor(p + 6);
    if (eq(p, "vCont?")) return reply("vCont;c;C;s;S");
    if (c == '?') { waiting = true; if (stopped) say_stopped(); return; } // 還沒停好：停好再回答
    if (c == 'H' || c == 'T') return reply("OK");
    if (c == 'D') { reply("OK"); return zt::post_to(session, "gdb.detach"); }
    if (c == 'k' || starts(p, "vKill")) { if (c == 'v') reply("OK"); return zt::post_to(session, "gdb.kill"); }
    if (starts(p, "vCont;") || c == 'c' || c == 's' || c == 'C' || c == 'S') {
        const char how = c == 'v' ? p[6] : c;
        if (!stopped) return reply("E01");
        waiting = true; // 停下來時才回答
        return zt::post_to(session, how == 's' || how == 'S' ? "gdb.step" : "gdb.continue");
    }
    if (c == 'g') {
        if (!stopped) return reply("E01");
        n = 0;
        for (int i = 0; i < kAll; ++i) for (int b = 0; b < width(i); ++b) add_byte(i < target::kRegs ? uint8_t(t.get(i) >> (8 * b)) : 0);
        return send();
    }
    if (c == 'G' || c == 'P') {
        if (!stopped) return reply("E01");
        int i = 0, end = kAll;
        if (c == 'P') {
            const uint64_t k = r.num();
            r.skip('=');
            if (!r.ok) return reply("E02");
            if (k >= uint64_t(kAll)) return reply("OK"); // Linux 版的 gdb 會多寫一個 orig_rax：我們沒有，當成寫了
            i = int(k), end = i + 1;
        }
        for (; i < end && r.ok && *r.p; ++i) {
            uint64_t v = 0;
            for (int b = 0; b < width(i); ++b) v |= uint64_t(r.byte()) << (8 * b);
            if (r.ok && i < target::kRegs) t.set(i, v);
        }
        return reply(r.ok ? "OK" : "E03");
    }
    if (c == 'm') {
        const uint64_t va = r.num();
        r.skip(',');
        uint64_t k = r.num();
        if (!r.ok) return reply("E01");
        if (k > kMax / 2) k = kMax / 2;
        n = 0;
        for (uint64_t i = 0; i < k; ++i) { uint8_t v; if (!t.read(va + i, &v, 1)) break; add_byte(v); } // 讀得到多少給多少
        if (!n && k) return reply("E14");
        return send();
    }
    if (c == 'M') {
        const uint64_t va = r.num();
        r.skip(',');
        const uint64_t k = r.num();
        r.skip(':');
        static uint8_t data[kMax / 2];
        if (!r.ok || k > sizeof data) return reply("E01");
        for (uint64_t i = 0; i < k; ++i) data[i] = r.byte();
        return reply(r.ok && stopped && t.write(va, data, uint32_t(k)) ? "OK" : "E14");
    }
    if ((c == 'Z' || c == 'z') && p[1] == '0' && p[2] == ',') {
        r.p = p + 3;
        const uint64_t va = r.num();
        if (!r.ok || !stopped) return reply("E01");
        if (c == 'z') t.del_break(va);
        else if (!t.add_break(va)) return reply("E14");
        return reply("OK");
    }
    reply(""); // 不支援
}

void gdb::take(uint8_t ch) {
    switch (where) {
    case 0:
        if (ch == '$') { where = 1; len = 0; sum = 0; escapes = 0; }
        else if (ch == 3) {
            if (!zt::in(session, "halted")) zt::post_to(session, "gdb.interrupt");
            else if (++escapes == 3) zt::post_to(session, "gdb.escape"); // gdb 沒說再見就不見了，換人在按
        }
        return;
    case 1:
        if (ch == '#') { where = 2; return; }
        sum = uint8_t(sum + ch);
        if (len < kMax) in[len] = char(ch);
        ++len;
        return;
    case 2: want = uint8_t(nibble(char(ch)) << 4); where = 3; return;
    default:
        want = uint8_t(want | (nibble(char(ch)) & 15));
        where = 0;
        const bool good = want == sum && len <= kMax;
        if (!no_ack) tx(good ? '+' : '-');
        if (!good) return;
        in[len] = 0;
        packet();
    }
}
