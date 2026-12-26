// 後段的流程（P7、P7b、P11），各自放在一起跑：
//   交接換版：z-update、z-handover（z-init），同一支服務的新舊兩份 z-turn
//   用網路除錯：z-netd、z-dbgnet、z-wire、z-gdb、走網路的那一份 z-session
//   新舊並存：z-update、z-drain（z-init），z-tlsd 的新舊兩份，連線隨機開、關
// 隨機當掉、z-init 換人、漏掉 event、等太久、做不成；安靜下來後要回到正常。
#include <zeton/scxml/arena.h>
#include <zeton/scxml/chart.h>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>
using namespace zeton::scxml;
using std::string;

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 5);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen;
std::vector<string> story;
struct Box { string name, file, name2; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> todo; int tries = 0, round = 0; };
std::vector<Box*> boxes;
std::function<void(Box&, const string&, const string&)> on_send_;   // 送出去
std::function<void(Box&, const string&)> act;                       // 進了一個 state，做它的函式
std::function<void(Box&, const string&, bool)> on_invoke_;
bool calm;

[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str());
    for (size_t i = story.size() > 45 ? story.size() - 45 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : boxes) if (b->c) { printf("  [%s]", b->name.c_str()); for (int k = 1; k < b->c->state_count(); ++k) if (b->c->state_id(k) && b->c->is(b->c->state_id(k))) printf(" %s", b->c->state_id(k)); printf("\n"); }
    exit(1);
}
bool in(const Box& b, const char* s) { return b.c && b.c->is(s); }
void pump(Box& b) { for (int n = 0; b.c && !b.todo.empty(); ++n) { if (n > 200) die(b.name + " 停不下來"); string e = b.todo.front(); b.todo.pop_front(); story.push_back("  " + b.name + " : " + e); b.c->send(e.c_str()); } }
void fire(Box& b, const string& e) { if (!b.c) return; story.push_back(b.name + " <- " + e); b.c->send(e.c_str()); pump(b); }
void stop(Box& b) { b.c = nullptr; b.todo.clear(); }
void start(Box& b, const string& file) {
    b.file = file; b.todo.clear(); b.tries = 0;
    if (!texts.count(file)) { std::ifstream f(dir + "/next/" + file + ".scxml"); if (!f) f.open(dir + "/" + file + ".scxml"); std::stringstream s; s << f.rdbuf(); texts[file] = s.str(); }
    constexpr size_t kMem = 96 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8);
    new (&b.arena) Arena(reinterpret_cast<uint8_t*>(b.mem.get()), kMem);
    b.c = new (b.arena.alloc(sizeof(Chart), alignof(Chart))) Chart();
    Hooks h; h.ctx = &b;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); act(b, s); };
    h.send = [](void* p, int, const char* e, const char* t) { on_send_(*static_cast<Box*>(p), e, t); };
    h.on_invoke = [](void* p, int, const char* id, const char*, const char*) { on_invoke_(*static_cast<Box*>(p), id, true); };
    h.on_cancel = [](void* p, int, const char* id) { on_invoke_(*static_cast<Box*>(p), id, false); };
    const char* err = nullptr; const string& s = texts[file];
    if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    b.c->start(); pump(b);
}
bool drop() { return !calm && !rnd(20); }
void walked(std::vector<string> files) {
    for (auto& f : files) { Box b; on_send_ = [](Box&, const string&, const string&) {}; act = [](Box&, const string&) {}; on_invoke_ = [](Box&, const string&, bool) {}; auto keep = seen; start(b, f); seen = keep;
        for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && !seen.count(f + "." + b.c->state_id(k))) printf("  沒走到 %s.%s\n", f.c_str(), b.c->state_id(k)); }
}

// ---- 交接換版 ----
void handover() {
    Box up{"z-update"}, ho{"z-handover"}, inst[2] = {{"甲"}, {"乙"}}; boxes = {&up, &ho, &inst[0], &inst[1]};
    std::deque<std::pair<int, string>> toinit, tosvc;       // 通道：z-init 收的、服務收的（哪一份）
    int old = 0, rights = 0; bool sealed = false, later[2] = {}; string rec = "none", uprec = "none"; int turn = 0; int kept = 0, undone = 0, cold = 0, quiet = 0; bool noisy = false, startho = false, endho = false;
    auto idx = [&](Box& b) { return &b == &inst[1] ? 1 : 0; };
    auto kill = [&](int i) { stop(inst[i]); if (rights == i) rights = -1; std::erase_if(toinit, [&](auto& m) { return m.first == i; }); std::erase_if(tosvc, [&](auto& m) { return m.first == i; }); };
    on_send_ = [&](Box& b, const string& e, const string& t) {
        if (&b == &inst[0] || &b == &inst[1]) { if (!drop()) toinit.push_back({idx(b), e + "#" + std::to_string(b.round)}); else noisy = true; return; }
        if (t == "#_old" || t == "#_new") { const int i = t == "#_old" ? old : !old; if (inst[i].c) { if (!drop()) tosvc.push_back({i, e + "#" + std::to_string(turn)}); else noisy = true; } return; }
        if (t == "#_handover") { ho.todo.push_back(e); return; }
    };
    on_invoke_ = [&](Box&, const string&, bool on) { if (on) startho = true; else endho = true; };
    act = [&](Box& b, const string& s) {
        auto say = [&](const char* e) { b.todo.push_back(e); };
        const bool bad = !calm && !rnd(12); 
        if (&b == &up) { if (s == "adopt") say(uprec == "handing" ? "update.handing" : "update.none"); else if (s == "check") say("update.handover"); else if (s == "handing") uprec = "handing"; else if (s == "idle") uprec = "none"; else if (s == "rollback") say("done"); return; }
        if (&b == &ho) {
            const int nw = !old;
            if (s == "adopt") { b.tries = 0; if (rec == "none") ++turn; say(("handover." + rec).c_str()); }
            if (s == "preparing") { rec = "undoing"; if (bad) { noisy = true; say("error.start"); } else later[nw] = true; }
            if (s == "switching") { if (inst[old].c && !in(inst[old], "frozen")) die("舊版還沒停就換手"); rights = -1; if (bad) { noisy = true; say("error.cap"); } else { rights = nw; b.tries = 0; say("done"); } }
            if (s == "starting") { rec = "starting"; if (++b.tries > 4) say("limit"); }
            if (s == "trial") b.tries = 0;
            if (s == "keeping") { kill(old); old = nw; ++kept; say("done"); }
            if (s == "returning") rec = "returning", b.tries = 0;
            if (s == "undoing") { if (rec != "undoing" || !b.tries) b.tries = 0; rec = "undoing"; later[nw] = false; kill(nw); if (!inst[old].c) say("error.gone"); else { rights = old; if (++b.tries > 4) say("limit"); } }
            if (s == "restarting") { rec = "cold"; later[nw] = false; kill(nw); kill(old); rights = old; ++cold; say("done"); }
            if (s == "end") { rec = uprec = "none"; if (!cold) ++undone; }
            return;
        }
        const int i = idx(b);
        if (s == "deciding") say(i == old ? "turn.mine" : "turn.later");
        if (s == "checking") { if (bad) noisy = true; say(bad ? "error.format" : "done"); }
        if (s == "restoring") { if (rights != i) die("還沒交過來就接上去"); if (!sealed) die("交接區還沒收好就接上去"); if (bad) noisy = true; say(bad ? "error.state" : "done"); }
        if (s == "working") { if (rights != i) die("沒有寫入權卻在動手"); sealed = false; }
        if (s == "settling") { const unsigned r = calm ? 9 : rnd(12); if (r == 0) { noisy = true; say("error.busy"); } else if (r > 1) { sealed = true; say("done"); } else noisy = true; }
    };
    auto settle = [&] { // 叫起、收掉 z-handover，建新版，從頭啟動
        for (bool more = true; more;) { more = false;
            if (startho) { startho = false; more = true; start(ho, "z-handover"); }
            if (endho) { endho = false; if (!in(up, "handing")) stop(ho); }
            for (int i = 0; i < 2; ++i) if (later[i]) { later[i] = false; more = true; inst[i].round = turn; start(inst[i], "z-turn"); }
            if (in(ho, "end")) { more = true; const bool c = !inst[old].c; stop(ho); if (c) start(inst[old], "z-turn"); fire(up, "done.invoke.handover"); }
            else if (!in(up, "handing") && !inst[old].c) { rights = old; start(inst[old], "z-turn"); }
            pump(ho); pump(up);
        }
        int busy = 0; for (int i = 0; i < 2; ++i) if (in(inst[i], "working") || in(inst[i], "settling")) { ++busy; if (rights != i) die("沒有寫入權卻在動手"); }
        if (busy > 1) die("兩版同時在動手");
    };
    auto move = [&] { if (!toinit.empty() && (tosvc.empty() || rnd(2))) { auto m = toinit.front(); toinit.pop_front(); const size_t k = m.second.find('#'); if (ho.c && std::stoi(m.second.substr(k + 1)) == turn) fire(ho, m.second.substr(0, k)); } else if (!tosvc.empty()) { auto m = tosvc.front(); tosvc.pop_front(); const size_t k = m.second.find('#'); inst[m.first].round = std::stoi(m.second.substr(k + 1)); fire(inst[m.first], m.second.substr(0, k)); } settle(); };
    auto crash = [&](int i) { if (!inst[i].c) return; story.push_back(inst[i].name + " 當掉"); noisy = true; kill(i); if (ho.c) fire(ho, i == old ? "old.fault" : "new.fault"); settle(); };
    constexpr int kRounds = 20000; int total[4] = {};
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); calm = false; toinit.clear(); tosvc.clear(); old = turn = 0; inst[0].round = inst[1].round = 0; rights = 0; sealed = false; rec = uprec = "none"; startho = endho = noisy = false; later[0] = later[1] = false; kept = undone = cold = 0;
        for (Box* b : boxes) stop(*b);
        start(inst[0], "z-turn"); start(up, "z-update"); settle();
        const bool smooth = !rnd(5); if (smooth) calm = true;           // 五輪有一輪什麼都不出錯：一定要換得成
        fire(up, "cmd.update"); settle();
        for (int n = 0, k = smooth ? 0 : rnd(120); n < k; ++n) switch (rnd(16)) {
            case 0: if (ho.c && !in(ho, "switching")) { story.push_back("等到時間"); if (!in(ho, "trial")) noisy = true; fire(ho, "timeout"); settle(); } break;
            case 1: for (Box& b : inst) if (in(b, "settling")) fire(b, "timeout"); settle(); break;
            case 2: if (!rnd(3)) crash(rnd(2)); break;
            case 3: if (!rnd(3)) { story.push_back("z-init 換人"); noisy = true; stop(ho); stop(up); startho = endho = false; toinit.clear(); start(up, "z-update"); settle(); } break;
            case 4: if (!rnd(3)) { noisy = true; fire(up, "cmd.rollback"); pump(ho); settle(); } break;
            case 5: if (in(up, "idle")) { fire(up, "cmd.update"); settle(); } break;
            default: move();
        }
        calm = true;
        for (int k = 0; k < 12; ++k) { while (!toinit.empty() || !tosvc.empty()) move(); for (Box& b : inst) if (in(b, "settling")) fire(b, "timeout"); if (ho.c) fire(ho, "timeout"); settle(); }
        if (!in(up, "idle") || ho.c) die("換版沒有做完");
        if (!!inst[0].c + !!inst[1].c != 1 || !in(inst[old], "working") || rights != old) die("最後不是剛好一版在做");
        if (smooth && kept != 1) die("什麼都沒出錯卻沒有換成");
        total[0] += kept; total[1] += cold; total[2] += smooth;
        for (Box* b : boxes) stop(*b);
    }
    printf("交接換版 %d 輪，都對得上；換成 %d 次，從頭啟動 %d 次\n", kRounds, total[0], total[1]);
    walked({"z-handover", "z-turn"});
}

// ---- 用網路除錯 ----
void wire() {
    Box netd{"z-netd"}, net{"z-dbgnet"}, wi{"z-wire"}, gdb{"z-gdb"}, term{"z-session"}; boxes = {&netd, &net, &wi, &gdb, &term};
    std::map<std::pair<Box*, Box*>, std::deque<string>> ring; int wrong = 0; bool locked = false, file = false, cable = true, watch = false, wantnet = false, wantgdb = false, offnet = false, offgdb = false;
    auto put = [&](Box& a, Box& b, const string& e) { if (!drop()) ring[{&a, &b}].push_back(e); };
    on_send_ = [&](Box& b, const string& e, const string& t) {
        if (t == "#_target") { if (e == "watch.on") watch = true; if (e == "watch.off") watch = false; return; }
        if (t == "#z-netd") put(net, netd, e);
        else if (t == "#z-dbgnet") put(netd, net, e);
        else if (&b == &net && t == "#_terminal") put(net, term, e);
        else if (&b == &net && t == "#_parent") put(net, wi, e);
        else if (&b == &term && t == "#_peer") put(term, net, e);
    };
    on_invoke_ = [&](Box& b, const string& id, bool on) { if (&b != &wi) return; if (id == "link") (on ? wantnet : offnet) = true; else (on ? wantgdb : offgdb) = true; };
    act = [&](Box& b, const string& s) {
        auto say = [&](const char* e) { b.todo.push_back(e); };
        if (&b == &net) { if (s == "checking") say(locked ? "error.locked" : "done"); if (s == "opening") say(!calm && !rnd(6) ? "error.busy" : "done"); if (s == "paired" && locked) die("鎖住了還配對得上"); }
        if (&b == &wi && s == "off" && file) say("wire.wanted");
        if (&b == &term) { if (s == "parsing" || s == "running" || s == "printing") say("done"); }
    };
    auto settle = [&] { for (int k = 0; k < 4; ++k) {
        if (offgdb) { offgdb = false; if (gdb.c) { if (!in(gdb, "end")) fire(gdb, "gdb.detach"); stop(gdb); } }  // 收掉以前先做 onexit
        if (offnet) { offnet = false; if (net.c) { stop(net); for (auto& [k2, q] : ring) if (k2.first == &net || k2.second == &net) q.clear(); fire(term, "peer.down.z-dbgnet"); fire(netd, "peer.down.z-dbgnet"); } }
        if (wantnet) { wantnet = false; start(net, "z-dbgnet"); fire(term, "peer.up.z-dbgnet"); }
        if (wantgdb) { wantgdb = false; start(gdb, "z-gdb"); }
        if (in(gdb, "end")) { stop(gdb); fire(wi, "done.invoke.gdb"); }
    } if (watch && !in(wi, "gdb")) die("沒有人在用 gdb，服務還被看著"); };
    auto move = [&](int a, int b) { auto& q = ring[{boxes[a], boxes[b]}]; if (q.empty()) return; string e = q.front(); q.pop_front(); fire(*boxes[b], e); settle(); };
    auto some = [&] { std::vector<std::pair<int, int>> v; for (int a = 0; a < 5; ++a) for (int b = 0; b < 5; ++b) if (!ring[{boxes[a], boxes[b]}].empty()) v.push_back({a, b}); if (v.empty()) return; auto [a, b] = v[rnd(v.size())]; move(a, b); };
    auto reset = [&](bool on) { wrong = 0; locked = false; fire(wi, on ? "cmd.connect" : "cmd.disconnect"); settle(); };
    constexpr int kRounds = 20000; int used = 0;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); calm = false; ring.clear(); wrong = 0; locked = watch = wantnet = wantgdb = offnet = offgdb = false; file = rnd(3); cable = true;
        for (Box* b : boxes) stop(*b);
        start(netd, "z-netd"); start(term, "z-session"); start(wi, "z-wire"); settle(); fire(netd, "address.ready");
        for (int n = 0, k = rnd(250); n < k; ++n) switch (rnd(24)) {
            case 0: if (in(net, "pairing")) { if (rnd(2)) fire(net, "code.ok"); else if (++wrong >= 5) { locked = true; fire(net, "limit"); } settle(); } break;
            case 1: if (cable && rnd(4)) break; cable = !cable; if (cable) fire(netd, "address.ready"); else fire(netd, "addresses.none"); break;
            case 2: if (in(net, "paired") && !rnd(6)) { fire(net, "client.gone"); settle(); } break;
            case 3: if (!rnd(8)) reset(rnd(4)); break;
            case 4: fire(wi, "cmd.gdb"); settle(); break;
            case 5: { static const char* const e[] = {"target.stopped", "gdb.continue", "gdb.step", "gdb.interrupt", "gdb.detach", "gdb.escape", "target.gone", "halt.failed", "target.running"}; if (gdb.c) { fire(gdb, e[rnd(9)]); settle(); } } break;
            case 6: if (net.c && !rnd(12)) { story.push_back("z-dbgnet 當掉"); stop(net); if (!rnd(6)) { for (auto& [k2, q] : ring) if (k2.first == &net) q.clear(); fire(wi, "error.invoke.link"); fire(term, "peer.down.z-dbgnet"); } else { if (rnd(3)) fire(wi, "peer.down.z-dbgnet"); fire(term, "peer.down.z-dbgnet"); start(net, "z-dbgnet"); fire(term, "peer.up.z-dbgnet"); } settle(); } break;
            case 7: if (!rnd(12)) { story.push_back("z-netd 當掉"); stop(netd); fire(net, "peer.down.z-netd"); settle(); start(netd, "z-netd"); fire(net, "peer.up.z-netd"); if (cable) fire(netd, "address.ready"); settle(); } break;
            case 8: fire(net, "timeout"); settle(); break;
            case 9: fire(term, in(term, "prompt") && rnd(2) ? "line.ready" : "timeout"); break;
            case 10: if (!rnd(12)) { story.push_back("z-debugd 當掉"); stop(gdb); watch = false; stop(wi); if (net.c) { stop(net); fire(term, "peer.down.z-dbgnet"); } wantnet = wantgdb = offnet = offgdb = false; for (auto& [k, q] : ring) if (k.first == &wi || k.second == &wi || k.first == &net) q.clear(); start(wi, "z-wire"); settle(); } break;
            default: some();
        }
        calm = true;
        for (int k = 0; k < 6; ++k) { for (int n = 0; n < 60; ++n) some(); for (auto& [k2, q] : ring) while (!q.empty()) { string e = q.front(); q.pop_front(); fire(*k2.second, e); settle(); } fire(net, "timeout"); fire(term, "timeout"); settle(); }
        const bool open = in(wi, "open"), paired = in(net, "paired");
        if (open != !!net.c) die("介面服務該在卻不在，或該收卻沒收");
        if (open && !in(net, locked ? "locked" : !cable ? "offline" : paired ? "paired" : "pairing")) die("z-dbgnet 不對");
        if (open && (in(wi, "ready") || in(wi, "gdb")) != paired) die("z-wire 不知道有沒有人連著");
        if (open ? !in(term, paired ? "prompt" : "absent") : !in(term, "offline") && !in(term, "absent")) die("走網路的終端機不對");
        used += paired; for (Box* b : boxes) stop(*b);
    }
    printf("用網路除錯 %d 輪，都對得上；最後還連著的 %d 輪\n", kRounds, used);
    walked({"z-dbgnet", "z-wire", "z-gdb"});
}
// ---- 新舊並存的換版 ----
void share() {
    Box up{"z-update"}, dr{"z-drain"}, inst[2] = {{"甲"}, {"乙"}}; boxes = {&up, &dr, &inst[0], &inst[1]};
    struct Mail { string e; int round; };
    std::deque<Mail> q[2]; int heard[2], conn[2], mark = 0, old = 0, door = 0, faults = 0, cut = 0; string rec = "none", uprec = "none"; bool open = false, end = false, away[2] = {}; int kept = 0, undone = 0, cold = 0, later = 0; bool allowcut = false;
    auto idx = [&](Box& b) { return &b == &inst[1] ? 1 : 0; };
    auto kill = [&](int i, bool fair) { if (conn[i] && !fair) die("還有連線就切斷了"); cut += conn[i]; conn[i] = 0; stop(inst[i]); q[i].clear(); heard[i] = 0; };
    auto boot = [&](int i) { start(inst[i], "z-tlsd"); };
    on_send_ = [&](Box& b, const string& e, const string& t) {
        if (t == "#_old" || t == "#_new") { const int i = t == "#_old" ? old : !old; if (inst[i].c && !drop()) q[i].push_back({e, mark}); return; }
        if (t == "#_update") { if (up.c) up.todo.push_back(e); return; }
        if (t == "#_drain") { if (dr.c) dr.todo.push_back(e); return; }
        if (t == "#z-netd") { if (!drop()) q[idx(b)].push_back({"netd.up", 0}); return; }
    };
    on_invoke_ = [](Box&, const string&, bool) {};
    act = [&](Box& b, const string& s) {
        auto say = [&](const char* e) { b.todo.push_back(e); };
        const bool bad = !calm && !rnd(12); const int nw = !old;
        if (&b == &up) {
            if (s == "adopt") say(uprec == "sharing" ? "update.sharing" : "update.none"); if (s == "check") say("update.drain");
            if (s == "sharing") { if (uprec == "sharing") { if (rec == "none" || rec == "waiting" || rec == "leaving") say("drain.settled"); } else { uprec = "sharing"; if (bad) say("error.start"); else open = true; } }
            if (s == "idle") uprec = "none"; if (s == "rollback" || s == "keep" || s == "swap") say("done"); return;
        }
        if (&b == &dr) {
            const string was = b.name2; b.name2 = s; later = 0;
            if (s == "adopt") say(("drain." + rec).c_str());
            if (s == "preparing") { rec = "preparing"; if (bad) say("error.start"); else later = 1; }
            if (s == "switching") { rec = "switching"; door = -1; later = bad ? 3 : 2; }   // 都要一下子才做完，中間 z-init 可能換人
            if (s == "trial") { rec = "trying"; faults = 0; ++mark; }
            if (s == "draining") { if (faults >= 3) die("一直當掉的新版留下來了"); rec = "waiting"; if (was != "trial") ++mark; if (!inst[old].c) say("old.fault"); }
            if (s == "removing") { kill(old, !inst[old].c || allowcut); old = nw; ++kept; say("done"); }
            if (s == "returning") { if (rec != "returning") b.tries = 0; rec = "returning"; if (!b.tries) ++mark; door = old; if (!inst[old].c) say("old.gone"); else if (++b.tries > 4) say("limit"); }
            if (s == "leaving") { if (rec != "leaving" || was == "adopt") ++mark; rec = "leaving"; if (!inst[nw].c) say("new.fault"); }
            if (s == "discarding") { kill(nw, !inst[nw].c || allowcut || rec == "preparing"); ++undone; say("done"); }
            if (s == "restarting") { rec = "cold"; kill(nw, true); kill(old, true); door = old; ++cold; away[old] = true; say("done"); }
            if (s == "end") rec = "none", end = true;
            return;
        }
        if (s == "preparing") say(!calm && !rnd(10) ? "error.clock" : "done");
    };
    auto settle = [&] {
        for (bool more = true; more;) { more = false;
            if (open) { open = false; more = true; dr.name2 = ""; start(dr, "z-drain"); }
            for (int i = 0; i < 2; ++i) if (away[i]) { away[i] = false; more = true; boot(i); }
            if (end) { end = false; more = true; stop(dr); allowcut = false; }
            if (!dr.todo.empty() || !up.todo.empty()) more = true;
            pump(dr); pump(up);
        }
        if (door < 0 || !inst[door].c) { if (!dr.c) die("入口沒有人收"); }
        if (up.c && in(up, "idle") && dr.c && in(dr, "trial")) die("還在試用，z-update 就走了");
    };
    auto look = [&] {   // z-init 看狀態頁，做完手上的
        if (!dr.c) return; const int nw = !old;
        if (later) { const int l = later; later = 0; if (l == 1) { boot(nw); fire(dr, "new.ready"); } else if (l == 2) { door = nw; fire(dr, "done"); } else fire(dr, "error.cap"); settle(); return; }
        if (in(dr, "draining") && !conn[old]) fire(dr, "old.empty");
        else if (in(dr, "leaving") && !conn[nw]) fire(dr, "new.empty");
        else if (in(dr, "returning") && inst[old].c && heard[old] == mark && !in(inst[old], "draining")) fire(dr, "old.back");
        settle();
    };
    auto move = [&] { const int i = rnd(2); if (q[i].empty()) return; Mail m = q[i].front(); q[i].pop_front(); if (m.round) heard[i] = m.round; fire(inst[i], m.e); settle(); };
    auto connect = [&] { if (door >= 0 && inst[door].c && in(inst[door], "serving") && conn[door] < 5) ++conn[door]; };
    auto closeone = [&](int i) { if (conn[i]) { --conn[i]; fire(inst[i], "connection.closed"); settle(); } };
    auto crash = [&](int i) {
        if (!inst[i].c) return; story.push_back(inst[i].name + " 當掉"); const bool isold = i == old; kill(i, true);
        if (!dr.c) { boot(i); settle(); return; }
        if (isold) { const bool again = in(dr, "preparing") || in(dr, "leaving") || in(dr, "discarding"); if (again) boot(i); fire(dr, "old.fault"); }
        else { if (in(dr, "trial")) { boot(i); if (++faults >= 3) fire(dr, "limit"); } else if (in(dr, "draining")) { boot(i); if (!rnd(6)) { kill(i, true); fire(dr, "new.gave_up"); } } else fire(dr, "new.fault"); }
        settle();
    };
    constexpr int kRounds = 20000; int total[4] = {}, blocked = 0;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); for (Box* b : boxes) stop(*b); calm = false; for (int i = 0; i < 2; ++i) { q[i].clear(); heard[i] = conn[i] = 0; away[i] = false; } mark = old = door = faults = cut = kept = undone = cold = 0; rec = uprec = "none"; open = end = allowcut = false; later = 0;
        boot(0); start(up, "z-update"); settle(); const bool smooth = !rnd(5); if (smooth) calm = true;
        for (int n = 0; n < 12; ++n) move(); for (int n = rnd(4); n > 0; --n) connect(); fire(up, "cmd.update"); settle();
        for (int n = 0, k = rnd(160); n < k; ++n) switch (rnd(18)) {
            case 0: case 1: connect(); break;
            case 2: closeone(rnd(2)); break;
            case 3: if (!smooth && dr.c && !in(dr, "trial") && !in(dr, "draining")) { fire(dr, "timeout"); settle(); } else if (in(dr, "trial") && !rnd(3)) { fire(dr, "timeout"); settle(); } break;
            case 4: { const int i = rnd(2); fire(inst[i], "timeout"); settle(); } break;
            case 5: if (!smooth && !rnd(3)) crash(rnd(2)); break;
            case 6: if (!smooth && !rnd(4)) { story.push_back("z-init 換人"); stop(dr); stop(up); end = false; later = 0; if (rec != "none") open = true; for (auto& a : away) a = false; settle(); start(up, "z-update"); settle(); } break;
            case 7: if (!smooth && !rnd(4)) { if (in(up, "sharing")) fire(up, "cmd.rollback"); else if (dr.c) fire(dr, "cmd.rollback"); pump(dr); settle(); } break;
            case 8: if (!smooth && !rnd(8) && (in(dr, "draining") || in(dr, "leaving"))) { allowcut = true; fire(dr, "cmd.now"); settle(); } break;
            case 9: if (in(up, "idle") && !dr.c) { fire(up, "cmd.update"); settle(); } break;
            case 10: case 11: if (dr.c) { const int i = in(dr, "leaving") ? !old : old; if (inst[i].c && heard[i] != mark) { fire(dr, "say.again"); settle(); } } break;
            case 12: case 13: look(); break;
            default: move();
        }
        calm = true;
        for (int k = 0; k < 14; ++k) {     // 先不關連線：z-update 不能被擋住，連線不能斷
            for (int n = 0; n < 40; ++n) move(); look(); if (dr.c && !in(dr, "draining")) { const int i = in(dr, "leaving") ? !old : old; if (in(dr, "leaving") && heard[i] != mark) fire(dr, "say.again"); else fire(dr, "timeout"); settle(); } else if (dr.c && heard[old] != mark) { fire(dr, "say.again"); settle(); }
            for (Box& b : inst) if (b.c) { fire(b, "timeout"); settle(); }
        }
        if (!in(up, "idle")) die("還在等舊版做完，擋住了別的服務換版");
        if (smooth && cut) die("什麼都沒出錯卻斷線了");
        if (dr.c) { ++blocked; const int i = in(dr, "leaving") ? !old : old; if (!in(inst[i], "draining")) die("該收尾的還在收新的連線"); }
        for (int n = 0; n < 12; ++n) { closeone(0); closeone(1); look(); }
        for (int n = 0; n < 40; ++n) move();
        if (dr.c) die("換版沒有做完"); if (!!inst[0].c + !!inst[1].c != 1 || !inst[old].c || door != old) die("最後不是剛好一版在收");
        if (!in(inst[old], "serving")) die("留下的那版沒有在服務");
        if (smooth && !kept) die("什麼都沒出錯卻沒有換成");
        total[0] += kept; total[1] += undone; total[2] += cold;
    }
    printf("新舊並存 %d 輪，都對得上；換成 %d 次，換回舊版 %d 次，從頭啟動 %d 次；邊等邊能換別的 %d 輪\n", kRounds, total[0], total[1], total[2], blocked);
    walked({"z-drain", "z-tlsd"});
}
int main(int, char** argv) { dir = argv[1]; handover(); wire(); share(); }
