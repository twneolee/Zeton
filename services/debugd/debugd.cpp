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
        if (n == len && n && n < 32 && !dir().e[i].name[n]) return int(i);
    }
    return -1;
}

class debugd {
    static abi::KlogCtl& ctl() { return *reinterpret_cast<abi::KlogCtl*>(svc::kKlogVa); }
    static char logged(uint32_t at) { return reinterpret_cast<const volatile char*>(svc::kKlogVa + 4096)[at % ctl().size]; }

    bool console = false;      // 序列埠歸我
    char line[48] = {};        // 沒有 z-shell 時，正在打的那一行
    uint32_t typed = 0;
    uint64_t left = 0;         // 什麼時候離開 GDB 模式
    // 終端機：z-shell 正在打的那一行（含提示字），現在畫在畫面最下面的樣子
    char shown[sizeof(svc::Term::line) + 1] = {};
    bool fresh = true;                // fresh：游標在一行的開頭
    uint8_t held = 0;                 // 日誌最後半行等了幾次
    words::Utf8 saying;               // z-shell 送來要印的字，收到一半的

    void put(char c) { if (c == '\n') tx('\r'); tx(c); fresh = c == '\n'; }
    void type(const char* s) { for (; *s; ++s) put(*s); }
    void wipe() { if (ctl().drawn) { tx('\r'); tx('\x1b'); tx('['); tx('K'); ctl().drawn = 0; fresh = true; } }
    void print_log(uint32_t end) {
        while (ctl().taken) {
            uint32_t at = ctl().printed;
            if (at == end) return;
            if (end - at > ctl().size) at = end - ctl().size; // 落後太多：平常是核心補印過了
            const char c = logged(at);
            if (c == '\n') tx('\r');
            tx_ready();             // 先等到可以送，再記、馬上送：中間被停掉才不會少一個字
            ctl().printed = at + 1; // 先記再印：核心等不及時會從這裡接下去
            tx(c);
            fresh = c == '\n';
        }
    }
    void print_log() { print_log(ctl().count); }
    static bool shell() { return zt::terminal().page && zt::up(zt::terminal().peer); }
    // 日誌、z-shell 印的字、正在打的那一行共用一條線：要印東西就先把那一行清掉，印完再畫回來
    void paint() {
        svc::Term* t = shell() ? zt::terminal().page : nullptr;
        char now[sizeof shown] = {};
        if (t) {
            const uint32_t seq = t->line_seq;
            svc::fence();
            words::Utf8 u;
            for (uint32_t i = 0, k = 0, n = t->line_len; i < n && i < sizeof t->line; ++i) {
                const uint32_t c = u.take(uint8_t(t->line[i]));
                if (c == words::Utf8::kMore) continue;
                if (c < ' ' || c == 127 || c == words::Utf8::kBad) now[k++] = '?';
                else for (uint32_t b = 0; b < u.n && k < sizeof now - 1; ++b) now[k++] = u.b[b];
            }
            svc::fence();
            if (seq & 1 || seq != t->line_seq) for (uint32_t i = 0; i < sizeof now; ++i) now[i] = shown[i]; // 正在改：下次再看
        }
        // 有一行要留在最下面時，日誌只印到整行；半行最多等 5 次，免得一直卡著
        uint32_t end = ctl().count;
        if (now[0] && end != ctl().printed && logged(end - 1) != '\n' && ++held < 5) while (end != ctl().printed && logged(end - 1) != '\n') --end;
        else held = 0;
        const bool talk = t && t->out_head != t->out_tail;
        if (talk || end != ctl().printed || !eq(now, shown)) wipe();
        print_log(end);
        if (t) for (int c, n = 0; n < int(sizeof t->out) && (c = svc::term_get(t->out, t->out_head, t->out_tail)) >= 0; ++n) { // 控制碼不照送：畫面不能被別人弄亂
            const uint32_t code = saying.take(uint8_t(c));
            if (code == '\n' || (code >= ' ' && code != 127 && code < 0x110000)) for (uint32_t b = 0; b < saying.n; ++b) put(saying.b[b]);
            else if (code == words::Utf8::kBad) put('?');
        }
        if (ctl().drawn || (t && t->out_head != t->out_tail)) return;
        for (uint32_t i = 0; i < sizeof now; ++i) shown[i] = now[i];
        if (!now[0]) return;
        if (!fresh) put('\n');
        ctl().drawn = 1; // 先記再畫：畫到一半被停掉，別人才知道要清
        for (const char* s = now; *s; ++s) tx(*s);
        fresh = false;
    }
    void command() { // z-shell 不在的時候只認得這一個，不然它壞了就不能除錯
        const uint32_t n = typed;
        typed = 0;
        if (n < 5 || n >= sizeof line || line[0] != 'g' || line[1] != 'd' || line[2] != 'b' || line[3] != ' ') return;
        const int id = find_service(line + 4, n - 4);
        if (id < 0 || uint32_t(id) == me()) return zt::log(id < 0 ? "gdb: no such service" : "gdb: cannot debug myself");
        g_gdb.begin(uint32_t(id));
        zt::log("gdb: connect now; the log waits until gdb detaches");
        zt::post("cmd.gdb");
    }
    void read_keys() {
        bool any = false;
        for (int k; (k = rx()) >= 0;) {
            const char c = char(k);
            if (c == '+' && sys::now() - left < zt::clock_hz() / 2) continue; // gdb 最後那個「收到」，不是人打的
            if (shell()) { any |= svc::term_put(zt::terminal().page->in, zt::terminal().page->in_head, zt::terminal().page->in_tail, &c, 1) != 0; typed = 0; continue; }
            if (c == '\r' || c == '\n') { command(); continue; }
            if (typed < sizeof line) line[typed++] = c;
        }
        if (any) zt::wake(zt::terminal().peer);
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
    ZT_ENTER(debugd, text) {
        ctl().taken = 1;
        if (zt::terminal().page) zt::terminal().page->shows_log = 1;
    }
    ZT_ON(debugd, text, cmd_gdb) { // z-shell 送來的帶著哪一支；自己認得的那個命令已經選好了
        if (!*zt::from()) return;
        g_gdb.begin(uint32_t(svc::index_of_number(zt::get<msg::cmd::gdb>().service, services()))); // 沒說是哪一支：-1，下面 #_target 會回 halt.failed
        zt::log("gdb: connect now; the log waits until gdb detaches");
    }
    ZT_ENTER(debugd, gdb) {
        wipe();
        shown[0] = 0;
        print_log();       // 還沒印的先印完
        ctl().taken = 2;   // 之後的先存著，核心也不要插進來
    }
    ZT_EXIT(debugd, gdb) {
        g_gdb.session = -1;
        left = sys::now();
    }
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
            if (ctl().taken == 1) paint();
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
static bool on_message(const char* ev, const svc::Body& body) { // 開著的那一份圖由框架照 key 交給它；這裡先補圖以外的
    const auto fault = svc::unpack<msg::service::fault>(body);     // service.* 開頭都一樣
    const int id = svc::index_of_number(fault.service, services());
    if (id < 0) { zt::log("a service.* event does not name a service, ignored"); return true; }
    target& t = target::of(uint32_t(id));
    if (!eq(ev, "service.fault") && !eq(ev, "service.trap")) {
        if (eq(ev, "service.gone") && t.session < 0) t.gone();
        return false;
    }
    t.kind = abi::FaultKind(fault.kind);
    if (t.open()) return false;
    zt::to_init(msg::target::done{.service = fault.service}); // 沒有位置了：不看，讓它照常重啟
    return true;
}
static zt::Sent on_send(int from, const char* to, const char* ev, const svc::Body& body) {
    if (eq(to, "#_init")) return zt::to_init(ev, body) ? zt::Sent::Ok : zt::Sent::Failed;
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
    if (!panel && (g_gdb.id >= services() || g_gdb.id == me())) { zt::post_to(from, "halt.failed"); return zt::Sent::Ok; } // 沒有這支，或是我自己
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
