// z-debugd — 序列埠、核心日誌、除錯（設計：階段二 §5）
// class debugd：主圖 z-debugd.scxml，序列埠現在給誰用。其他三張圖見 debugd.h
//
// 它死了系統照常：核心接手印日誌；z-init 收回中斷線、放掉停著的服務、重啟它。
#include "debugd.h"

ZT_CHART("z-debugd.scxml")

int find_service(const char* name, uint32_t len) {
    for (uint32_t i = 0; i < services(); ++i) {
        uint32_t n = 0;
        while (n < len && n < 32 && dir().e[i].name[n] == name[n]) ++n;
        if (n == len && n < 32 && !dir().e[i].name[n]) return int(i);
    }
    return -1;
}

class debugd {
    static abi::KlogCtl& ctl() { return *reinterpret_cast<abi::KlogCtl*>(svc::kKlogVa); }
    static char logged(uint32_t at) { return reinterpret_cast<const volatile char*>(svc::kKlogVa + 4096)[at % ctl().size]; }

    bool console = false;      // 序列埠歸我
    char line[48] = {};        // 正在打的那一行
    uint32_t typed = 0;

    static void type(const char* s) { for (; *s; ++s) { if (*s == '\n') tx('\r'); tx(*s); } }
    void print_log() {
        while (ctl().taken) {
            uint32_t at = ctl().printed;
            const uint32_t end = ctl().count;
            if (at == end) return;
            if (end - at > ctl().size) at = end - ctl().size; // 落後太多：平常是核心補印過了
            const char s[] = {logged(at), 0};
            ctl().printed = at + 1; // 先記再印：核心等不及時會從這裡接下去
            type(s);
        }
    }
    void command() { // z-shell（P4）做好以前，只認得這一個
        const uint32_t n = typed;
        typed = 0;
        if (n < 5 || n >= sizeof line || line[0] != 'g' || line[1] != 'd' || line[2] != 'b' || line[3] != ' ') return;
        const int id = find_service(line + 4, n - 4);
        if (id < 0 || uint32_t(id) == zt::id()) return zt::log(id < 0 ? "gdb: no such service" : "gdb: cannot debug myself");
        g_gdb.begin(uint32_t(id));
        zt::log("gdb: connect now; the log waits until gdb detaches");
        zt::post("cmd.gdb");
    }
    void read_keys() {
        for (;;) { // 經核心讀：bdm 也要知道有人按鍵（P3 模組搬走後改成自己讀）
            sys::Msg m;
            sys::raw(abi::Op::DebugGetc, 0, m);
            if (int64_t(m.mr[0]) < 0) return;
            const char c = char(m.mr[0]);
            if (c == '\r' || c == '\n') { command(); continue; }
            if (typed < sizeof line) line[typed++] = c;
            zt::log(Text().s("key ").s(uint8_t(c) < 100 ? "0" : "").s(uint8_t(c) < 10 ? "0" : "").d(uint8_t(c)).b);
        }
    }
    void serial() {
        if (!zt::in(0, "gdb")) return read_keys();
        for (int c; (c = rx()) >= 0;) g_gdb.take(uint8_t(c));
    }

  public:
    ZT_ENTER(debugd, attach) {
        for (uint32_t id = 0; id < services(); ++id) { // 上一次留下的停點：不清掉的話，服務會停在沒有人知道的地方
            settings(id).enabled = 0;
            for (auto& s : settings(id).stop) s = svc::StopAt{};
        }
        trace_reset();
        g_mailbox.session = zt::open("z-mailbox.scxml", &g_mailbox);
        console = dir().magic == svc::kDirMagic && dir().console_kind && ctl().magic == abi::kKlogMagic;
        zt::post(console ? "console.ok" : "console.none");
    }
    ZT_ENTER(debugd, text) { ctl().taken = 1; }
    ZT_ENTER(debugd, gdb) {
        print_log();       // 還沒印的先印完
        ctl().taken = 2;   // 之後的先存著，核心也不要插進來
    }
    ZT_EXIT(debugd, gdb) { g_gdb.session = -1; }
    ZT_ENTER(debugd, flushing) {
        type("\r\n");
        const uint32_t behind = ctl().count - ctl().printed;
        if (behind > ctl().size) type(Text().s("[z-debugd] ").d(behind - ctl().size).s(" characters of the log were lost\n").b);
        ctl().taken = 1;
        print_log();
        if (g_gdb.failed) zt::log("gdb: cannot stop that service");
        zt::post("done");
    }
    ZT_ENTER(debugd, quiet) { console = false; }

    void work() { // 每 50 ms、和每次醒來
        if (console && !ctl().taken) zt::post("console.lost"); // 核心收回去了
        else if (console) {
            serial();
            sys::call(svc::kSlotConsoleIrq, abi::Method::IrqAck);
            serial(); // 遮著的時候才到的字，上緣觸發的線不會再通知一次
            if (ctl().taken == 1) print_log();
        }
        g_mailbox.tick();
        for (uint32_t id = 0; id < services(); ++id) {
            if (dir().trace) forward(id);
            keep_place(id);
            target::of(id).tick();
        }
    }
};

// ---- 圖和圖之間、和 z-init 之間 ----
// z-init 說某一支服務怎麼了
static bool on_message(const char* ev, uint64_t data) {
    const uint32_t id = uint32_t(data & 0xFF);
    const char head[] = "service.";
    for (uint32_t i = 0; head[i]; ++i) if (ev[i] != head[i]) return false;
    if (id >= services()) return true;
    target& t = target::of(id);
    const bool fault = eq(ev, "service.fault"), trap = eq(ev, "service.trap");
    if (fault || trap) {
        t.kind = abi::FaultKind(data >> 8);
        if (!t.open()) zt::to_init("debug.done", id); // 沒有位置了：不看，讓它照常重啟
    }
    if (t.session < 0) { if (eq(ev, "service.gone")) t.gone(); return true; }
    zt::post_to(t.session, ev);
    return true;
}
static zt::Sent on_send(int from, const char* to, const char* ev) {
    if (eq(to, "#_init")) {
        target* t = target::by_session(from);
        for (uint32_t id = 0; t && id < services(); ++id) if (&target::of(id) == t) return zt::to_init(ev, id) ? zt::Sent::Ok : zt::Sent::Failed;
        return zt::Sent::Failed;
    }
    if (eq(to, "#_watchers")) {
        target* t = target::by_session(from);
        if (t && t->watchers & kGdb && g_gdb.session > 0 && &target::of(g_gdb.id) == t) zt::post_to(g_gdb.session, ev);
        return zt::Sent::Ok;
    }
    if (!eq(to, "#_target")) return zt::Sent::NotMine;
    const bool panel = from == g_mailbox.session;
    if (!panel) g_gdb.session = from;
    if (panel && g_mailbox.id < 0) return zt::Sent::Failed;
    target& t = target::of(panel ? uint32_t(g_mailbox.id) : g_gdb.id);
    const uint8_t who = panel ? kPanel : kGdb;
    if (eq(ev, "watch.on")) {
        if (t.watchers & who) return zt::Sent::Ok;
        if (!t.open()) { if (!panel) zt::post_to(from, "halt.failed"); return zt::Sent::Ok; }
        t.watchers |= who;
    } else if (eq(ev, "watch.off")) {
        if (!(t.watchers & who) || (panel && t.has_stops())) return zt::Sent::Ok; // 面板還有別的停點
        t.watchers &= uint8_t(~who);
    }
    if (t.session >= 0) zt::post_to(t.session, ev);
    return zt::Sent::Ok;
}

int main() {
    zt::on_message(on_message);
    zt::on_send(on_send);
    zt::poll([] { zt::self<debugd>().work(); }, 50); // 日誌和飛行紀錄都沒有人來叫：每 50 ms 看一次
    return zt::run<debugd>();
}
