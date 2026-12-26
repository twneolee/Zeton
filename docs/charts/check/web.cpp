// 從瀏覽器連回來（P16）：z-webd、每條連線一份 z-visit，z-tlsd 的 z-gate 和每條一份 z-tls，z-netd 每條一份 z-tcp，z-logind 每個終端機一份 z-login。
// 隨機當掉、斷網、換版、改給誰用、開關、斷線、登入登出、漏掉 event。
// 隨時檢查：門關著就沒有在聽、只收區域網路時外面進不來、沒登入的不會超過上限；安靜下來後該開的開著、該關的關著、沒有卡著的連線、斷線的人沒有還登入著。
#include <zeton/scxml/arena.h>
#include <zeton/scxml/chart.h>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>
using namespace zeton::scxml;
using std::string;

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 4);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen, expected;
std::vector<string> story;
bool calm;
struct Box { string name, file, last; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> todo; bool fresh = false; int id = 0, tries = 0; };
using P = std::unique_ptr<Box>;
struct Conn { P tcp, tls, visit, login; bool outside = false, told = false; };
constexpr int kGuests = 3;
std::map<int, Conn> conns; int nextid;
P webd, gate;
struct Mail { int id; string e; int who; };
std::map<string, std::deque<Mail>> ring;             // to_tlsd、to_webd、to_login、to_visit
bool net, netd, data_ok, want; int who, asked; // who：設定給誰用（1 區域網路、2 外面）；asked：門現在照哪一個聽
int listening;                                       // z-netd 現在替 z-tlsd 聽的：0 沒有
int lease; long total[4];

bool in(const P& b, const char* s) { return b && b->c && b->c->is(s); }
string where(const Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str());
    for (size_t i = story.size() > 60 ? story.size() - 60 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : {webd.get(), gate.get()}) if (b) printf("  [%s]%s\n", b->name.c_str(), where(*b).c_str());
    for (auto& [i, c] : conns) for (Box* b : {c.tcp.get(), c.tls.get(), c.visit.get(), c.login.get()}) if (b) printf("  [%s]%s\n", b->name.c_str(), where(*b).c_str());
    printf("  網路 %d z-netd %d 要開 %d 給誰 %d 在聽 %d\n", net, netd, want, who, listening); exit(1);
}
void post(const P& b, const string& e) { if (b) b->todo.push_back(e); }
void mail(const string& to, int id, const string& e, int w = 0) { if (calm || rnd(12)) ring[to].push_back({id, e, w}); }
void out(void* x, int, const char* e, const char* t) {
    Box& b = *static_cast<Box*>(x); const string to = t, ev = e;
    if (to == "#z-tlsd") mail("tlsd", 0, ev, who);
    else if (b.file == "z-gate") mail("webd", 0, ev);
    else if (to == "#_parent") { if (b.file == "z-visit") post(webd, ev); }
    else if (to == "#_terminal") mail("login", b.id, ev);
    else if (b.file == "z-login" && to == "#_peer") mail("visit", b.id, ev);
}
P make(const string& file, int id = 0) {
    P p = std::make_unique<Box>(); Box& b = *p; b.file = file; b.name = file + (id ? std::to_string(id) : ""); b.id = id;
    string& s = texts[file]; if (s.empty()) { std::ifstream f(dir + "/next/" + file + ".scxml"); if (!f) f.open(dir + "/" + file + ".scxml"); std::stringstream q; q << f.rdbuf(); s = q.str(); }
    constexpr size_t kMem = 64 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8); b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), kMem, 0}; b.c = Chart::create(b.arena);
    Hooks h; h.ctx = &b; h.send = out;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; b.fresh = true; if (b.last != s) b.tries = 0; b.last = s; seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); };
    const char* err = nullptr; if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(file + "." + b.c->state_id(k));
    b.c->start(); return p;
}
bool bad(unsigned n) { return !calm && !rnd(n); }
// 進了一個 state，做它的函式
void act(Box& b) {
    b.fresh = false; auto say = [&](const char* e) { b.todo.push_back(e); }; auto is = [&](const char* s) { return b.c->is(s); };
    if (b.file == "z-webd") { if (is("off") && want) say("web.wanted"); return; }
    if (b.file == "z-gate") {
        if (is("shut") || is("retired")) { listening = 0; if (is("shut")) for (auto& [i, c] : conns) post(c.tls, "cmd.close"); }
        if (is("certifying")) say(!data_ok || bad(15) ? "error.write" : "done");
        if (is("listening")) { listening = 0; if (!netd || !net) say("error.offline"); else if (bad(12)) say("error.busy"); else { listening = asked; if (asked == 1) for (auto& [i, c] : conns) if (c.outside) post(c.tls, "cmd.close"); say("done"); } }
        if (is("open")) lease = 0;
        return;
    }
    Conn& c = conns[b.id];
    if (b.file == "z-tcp") { if (is("choosing")) say("dial.in"); return; }
    if (b.file == "z-tls") {
        if (is("choosing")) say("dial.in");
        if (is("accepting")) { if (!in(c.tcp, "offered")) say("error.lost"); else { post(c.tcp, "cmd.accept"); say("done"); } }
        if (is("shaking")) say(bad(8) ? "error.tls" : "done");
        if (is("open") && !c.visit) { if (in(webd, "serving")) { post(webd, "visit.arrived"); c.visit = make("z-visit", b.id); } else say("cmd.close"); }
        if (is("closing")) say("done");
        return;
    }
    if (b.file == "z-visit") { if (is("closing")) say("done"); if (is("answering") && bad(6)) say("error.origin"); return; }
    if (b.file == "z-login") { if (is("checking")) say(bad(3) ? "error.denied" : "done"); if (is("starting")) say(bad(8) ? "error.full" : "session.up"); if (is("resuming")) say("session.up"); if (is("creating")) die("從網路建了第一個帳號"); }
}
std::vector<Box*> all() { std::vector<Box*> v; for (Box* b : {webd.get(), gate.get()}) if (b) v.push_back(b); for (auto& [i, c] : conns) for (Box* b : {c.tcp.get(), c.tls.get(), c.visit.get(), c.login.get()}) if (b) v.push_back(b); return v; }
void sweep() {
    for (int n = 0;; ++n) {
        if (n > 3000) die("停不下來"); bool more = false;
        for (Box* b : all()) if (b->fresh) { act(*b); more = true; break; } else if (!b->todo.empty()) { string e = b->todo.front(); b->todo.pop_front(); story.push_back("  " + b->name + " : " + e); b->c->send(e.c_str()); more = true; break; }
        if (more) continue;
        for (auto it = conns.begin(); it != conns.end();) {
            Conn& c = it->second;
            if (in(c.visit, "closed")) { c.visit.reset(); post(c.tls, "cmd.close"); more = true; }
            if (in(c.tls, "closed")) { c.tls.reset(); post(c.tcp, "cmd.close"); if (c.visit) post(c.visit, "error.cut"); more = true; }
            if (in(c.tcp, "closed")) { c.tcp.reset(); if (c.tls) post(c.tls, in(c.tls, "open") ? "error.cut" : "error.lost"); more = true; }
            if (c.visit && in(c.visit, "linked")) { const bool k = in(c.login, "using") || in(c.login, "resuming"); if (k && in(c.visit, "guest")) { post(c.visit, "visitor.known"); more = true; } if (!k && in(c.visit, "member")) { post(c.visit, "visitor.unknown"); more = true; } }
            if (c.login && in(c.login, "absent")) { c.login.reset(); more = true; }   // 網路來的：沒有了就收掉
            if (!c.tcp && !c.tls && !c.visit && !c.login) it = conns.erase(it); else ++it;
        }
        int g = 0; for (auto& [i, c] : conns) g += c.visit && !in(c.visit, "member") && !in(c.visit, "closing");
        for (auto& [i, c] : conns) if (g > kGuests && c.visit && !in(c.visit, "member") && !in(c.visit, "answering") && !in(c.visit, "closing")) { post(c.visit, "visit.evicted"); more = true; break; }
        if (!more && g > kGuests + 1) die("沒登入的太多");
        if (!more) break;
    }
    if (in(gate, "shut") && listening) die("門關著卻還在聽");
}
void fire(const P& b, const string& e) { if (!b) return; story.push_back(b->name + " <- " + e); b->c->send(e.c_str()); sweep(); }
void connect(bool outside) {
    if (!listening || !net || !netd || conns.size() > 8) return;
    if (outside && listening == 1) return;
    if (!gate) die("沒有門卻進得來");
    const int id = ++nextid; story.push_back("有人連進來 " + std::to_string(id)); Conn& c = conns[id]; c.outside = outside; ++total[0]; c.tcp = make("z-tcp", id); c.tls = make("z-tls", id); sweep();
}
void deliver(const string& to) {
    auto& q = ring[to]; if (q.empty()) return; Mail m = q.front(); q.pop_front();
    if (to == "tlsd") { if (!gate) return; if (m.e == "webd.open") { lease = 0; const bool ch = asked != m.who; asked = m.who; if (ch && in(gate, "open")) { fire(gate, "scope.changed"); return; } } fire(gate, m.e); return; }
    if (to == "webd") { fire(webd, m.e); return; }
    auto it = conns.find(m.id);
    if (to == "visit") { if (it != conns.end() && in(it->second.visit, "linked")) fire(it->second.visit, m.e); else if (webd) { webd->id = m.id; fire(webd, m.e); webd->id = 0; } return; }
    if (it == conns.end()) return; Conn& c = it->second;
    if (!c.login) { if (m.e != "term.ready") return; c.login = make("z-login", m.id); sweep(); }
    if (c.login) fire(c.login, m.e);
}
void tlsd_dies() { story.push_back("z-tlsd 當掉"); gate.reset(); listening = 0; ring["webd"].clear(); for (auto& [i, c] : conns) { c.tls.reset(); post(c.tcp, "peer.down"); post(c.visit, "peer.down.z-tlsd"); } fire(webd, "peer.down.z-tlsd"); sweep(); }
void tlsd_up() { gate = make("z-gate"); asked = 0; sweep(); fire(webd, "peer.up.z-tlsd"); }
void webd_dies() { story.push_back("z-webd 當掉"); webd.reset(); for (auto& [i, c] : conns) { c.visit.reset(); post(c.tls, "peer.down"); post(c.login, "peer.down.z-webd"); } if (gate) fire(gate, "peer.down.z-webd"); sweep(); }
void webd_up() { webd = make("z-webd"); sweep(); for (auto& [i, c] : conns) post(c.login, "peer.up.z-webd"); sweep(); }
void lost_net() { listening = 0; for (auto& [i, c] : conns) post(c.tcp, "address.lost"); if (gate) fire(gate, "netd.lost"); sweep(); }
void timeout(Box* b) {
    auto is = [&](const char* s) { return b->c->is(s); };
    const char* e = "timeout";
    if (b->file == "z-gate" && is("open")) { if (++lease < 3) return; }
    if (b->file == "z-gate" && is("waiting") && ++lease > 6) e = "lease.expired";
    if (b->file == "z-visit" && is("guest") && ++b->tries > 8) e = "limit";
    if (b->file == "z-tcp" && is("closing")) e = "tcp.closed";
    story.push_back(b->name + " <- " + e); b->c->send(e); sweep();
}
int main(int, char** argv) {
    dir = argv[1]; const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 10000;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); ring.clear(); conns.clear(); calm = false; nextid = 0; net = rnd(4); netd = true; data_ok = true; want = rnd(2); who = 1; asked = listening = lease = 0;
        gate.reset(); webd = make("z-webd"); tlsd_up();
        auto some = [&] { static const char* const k[] = {"tlsd", "webd", "login", "visit"}; deliver(k[rnd(4)]); };
        for (int n = 0, k = rnd(400); n < k; ++n) {
            Conn* c = nullptr; if (!conns.empty()) c = &std::next(conns.begin(), rnd(conns.size()))->second;
            switch (rnd(26)) {
                case 0: case 1: case 2: connect(!rnd(3)); break;
                case 3: case 4: if (c && in(c->visit, "reading")) fire(c->visit, "request.ready"); else if (c && in(c->visit, "answering")) fire(c->visit, rnd(3) ? "upgrade.ready" : "done"); break;
                case 5: case 6: if (c && in(c->login, "asking")) fire(c->login, rnd(2) ? "login.entered" : "login.returning"); break;
                case 7: if (c && in(c->login, "using") && !rnd(3)) fire(c->login, rnd(2) ? "session.lock" : "session.down"); break;
                case 8: if (c && c->tcp && !rnd(3)) fire(c->tcp, "tcp.reset"); break;
                case 9: if (c && c->visit && !rnd(3)) fire(c->visit, in(c->visit, "linked") ? (rnd(2) ? "socket.closed" : "error.format") : "tls.finished"); break;
                case 10: case 11: { auto v = all(); if (!v.empty()) timeout(v[rnd(v.size())]); } break;
                case 12: if (!rnd(3) && webd) { want = !want; fire(webd, want ? "cmd.web_on" : "cmd.web_off"); } break;
                case 13: if (!rnd(4) && webd && want) { who = 3 - who; fire(webd, "cmd.web_on"); } break;
                case 14: if (!rnd(5)) { net = !net; if (!net) lost_net(); } break;
                case 15: if (!rnd(6) && netd) { story.push_back("z-netd 當掉"); netd = false; listening = 0; for (auto& [i, x] : conns) { x.tcp.reset(); post(x.tls, in(x.tls, "open") ? "error.cut" : "error.lost"); } if (gate) fire(gate, "peer.down.z-netd"); sweep(); } else netd = true; break;
                case 16: if (gate) { if (!rnd(6)) tlsd_dies(); } else tlsd_up(); break;
                case 17: if (webd) { if (!rnd(6)) webd_dies(); } else webd_up(); break;
                case 18: if (!rnd(6)) { story.push_back("z-logind 當掉"); for (auto& [i, x] : conns) x.login.reset(); sweep(); } break;
                case 19: if (gate && !rnd(5)) fire(gate, in(gate, "retired") ? "gate.resume" : "gate.retire"); break;
                case 20: if (!rnd(6)) data_ok = !data_ok; break;
                default: some();
            }
        }
        calm = true; net = netd = data_ok = true; if (!gate) tlsd_up(); if (!webd) webd_up(); if (in(gate, "retired")) fire(gate, "gate.resume");
        auto rest = [&](int times) { for (int k = 0; k < times; ++k) { for (int n = 0; n < 12; ++n) for (const char* q : {"tlsd", "webd", "login", "visit"}) deliver(q); { std::vector<string> names; for (Box* b : all()) names.push_back(b->name); for (auto& nm : names) for (Box* b : all()) if (b->name == nm) { timeout(b); break; } } } for (int n = 0; n < 30; ++n) for (const char* q : {"tlsd", "webd", "login", "visit"}) deliver(q); };
        rest(14);
        if (want != in(gate, "open")) die(want ? "該開的門沒有開" : "說要關，門卻還開著");
        if (!in(webd, want ? "serving" : "off")) die("z-webd 不對"); if (want && listening != who) die("給誰用不對");
        for (auto& [i, c] : conns) { if (!c.visit && c.login) die("斷線的人還登入著"); if (!c.visit || !c.tls || !c.tcp) die("有連線卡著"); if (in(c.login, "using") != in(c.visit, "member")) die("登入了沒有對不上"); if (c.outside && who == 1) die("外面的人還連著"); }
        if (!want && !conns.empty()) die("關了還有人連著");
        total[1] += conns.size();
        if (want) {   // 真的連得進來、登入得了
            for (auto& [i, c] : conns) post(c.tcp, "tcp.reset"); sweep(); rest(3); connect(false); if (conns.empty()) die("連不進來"); const int id = nextid;
            if (!in(conns[id].visit, "reading")) die("連進來沒有人理"); fire(conns[id].visit, "request.ready"); fire(conns[id].visit, "upgrade.ready"); for (int n = 0; n < 8; ++n) for (const char* q : {"login", "visit"}) deliver(q);
            if (!in(conns[id].login, "asking")) die("看不到登入畫面"); fire(conns[id].login, "login.entered"); if (!in(conns[id].visit, "member")) die("登入不了"); ++total[2];
        }
    }
    for (auto& e : expected) if (!seen.count(e)) printf("  沒走到 %s\n", e.c_str());
    printf("從瀏覽器連回來 %d 輪，都對得上；連進來 %ld 次，最後都登入得了 %ld 輪\n", kRounds, total[0], total[2]);
}
