// 命令列的流程放在一起跑：z-shell（主圖和兩份 z-session）、z-debugd、z-inputd、z-chart（看流程圖，z-session 叫起的）。
// 隨機當掉、序列埠給 GDB、核心收回序列埠、鍵盤出錯、按 Ctrl+C、等太久、工作做不成。服務之間的通道重啟時不清，偶爾會掉。
// 隨時檢查：要先問的命令，沒有同意就不會執行；一個終端機一次只做一件事。
// 安靜下來後檢查：送字的那支說可以用，那一份就在等命令；說沒有，就是 absent；主圖知道還有沒有終端機。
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

enum { Dbg, Inp, Shell, Pic, Count };
const char* const kNames[Count] = {"z-debugd", "z-inputd", "z-shell", "z-chart"};
struct Box { string file; int host = 0, peer = -1; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> names; bool ask = false, gdb = false, job = false; };
std::mt19937 rng(11);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
Box dbg, inp, shell, pic, term[2]; // term[0] 的字從 z-debugd 來，term[1] 從 z-inputd 來
std::deque<string> ring[Count][Count];
std::deque<std::pair<Box*, string>> inner;
bool alive[Count], calm, serial, keyboard, keybroken, screen, layout[5];
Box* owner = nullptr;              // 誰叫起 z-chart（z-init 記的）
int view[2], want, shown;          // 兩個終端機各要看哪一張；z-chart 收到的、畫出來的
int gen[Count], seen_gen[Count][Count];
std::vector<string> story;
std::set<string> seen;

[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str());
    for (size_t i = story.size() > 40 ? story.size() - 40 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : {&dbg, &inp, &shell, &pic, &term[0], &term[1]}) if (b->c) { printf("  [%s %d]", b->file.c_str(), b->peer); for (int k = 1; k < b->c->state_count(); ++k) if (b->c->state_id(k) && b->c->is(b->c->state_id(k))) printf(" %s", b->c->state_id(k)); printf("\n"); }
    exit(1);
}
bool in(const Box& b, const char* s) { return b.c && b.c->is(s); }
int who(const string& n) { for (int i = 0; i < Count; ++i) if (n == kNames[i]) return i; return -1; }
void put(int from, int to, const string& ev) { if (calm || rnd(25)) ring[from][to].push_back(ev); } // 通道滿了會丟
void on_send(void* x, int, const char* ev, const char* to) {
    Box& b = *static_cast<Box*>(x);
    const string t = to;
    if (&b == &pic) { put(Pic, Shell, ev); return; }
    if (t == "#_chart") { if (owner == &b) put(Shell, Pic, string(ev) + "#" + char('0' + view[&b - term])); return; }
    if (t == "#_parent") { inner.push_back({&shell, ev}); return; }
    if (t == "#_peer") { put(b.host, b.peer, ev); return; }
    if (t == "#_terminal") { put(b.host, Shell, ev); return; } // 這裡沒有 z-logind，直接接 z-shell；登入在 login.cpp
    if (t == "#z-usbd") return; // USB 那邊在 services.cpp
    const int id = who(t.substr(1));
    if (id < 0) die("不認得 " + t);
    put(b.host, id, ev);
}
void load(Box& b, const char* file, int host, int peer);
void fire(Box& b, const string& ev);
void drop() { owner = nullptr; alive[Pic] = false; pic.c = nullptr; ring[Shell][Pic].clear(); ring[Pic][Shell].clear(); } // 收掉
void load(Box& b, const char* file, int host, int peer) {
    b.file = file; b.host = host; b.peer = peer; b.ask = b.gdb = b.job = false;
    string& s = texts[b.file];
    if (s.empty()) { std::ifstream f(dir + "/next/" + b.file + ".scxml"); if (!f || b.file == "z-inputd") { f.close(); f.clear(); f.open(dir + "/" + b.file + ".scxml"); } std::stringstream q; q << f.rdbuf(); s = q.str(); }      // z-inputd 測現在的
    if (!b.mem) b.mem.reset(new uint64_t[1 << 13]);
    std::fill(b.mem.get(), b.mem.get() + (1 << 13), 0);
    b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), size_t(8) << 13, 0};
    b.c = Chart::create(b.arena);
    b.names.clear();
    Hooks h;
    h.ctx = &b;
    h.send = on_send;
    h.on_invoke = [](void* p, int, const char*, const char*, const char* src) {
        if (string(src) != "z-chart") return;
        Box& b = *static_cast<Box*>(p);
        if (owner || (!calm && !rnd(15))) { inner.push_back({&b, "error.invoke.chart"}); return; } // 別的終端機正在看，或叫不起來
        owner = &b; alive[Pic] = true; load(pic, "z-chart", Pic, -1);
    };
    h.on_cancel = [](void* p, int, const char*) { if (owner == p) drop(); };
    h.on_enter = [](void* p, int, const char* s) {
        Box& b = *static_cast<Box*>(p);
        const string st = s;
        seen.insert(b.file + "." + st);
        if (b.file != "z-session") return;
        if (st == "running" && b.ask) die("沒有同意就執行了");
        if (st == "running" && b.job) die("上一件還沒完又做下一件");
        if (st == "working") b.job = true;
        if (st == "printing" || st == "offline" || st == "absent") b.job = b.gdb = b.ask = false; // 不等了
        if (st == "prompt") b.ask = false;
    };
    const char* err = nullptr;
    if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) printf("%s 讀不懂：%s\n", b.file.c_str(), err), exit(1);
    b.c->start();
}
const char* result(Box& b) { // 進來就做完、當場有結果的
    if (&b == &dbg) return in(b, "attach") ? (serial ? "console.ok" : "console.none") : in(b, "flushing") ? "done" : nullptr;
    if (&b == &inp) return in(b, "waiting") ? (keyboard && !keybroken ? "source.ready" : "sources.none") : nullptr;
    if (&b == &pic) {
        if (in(b, "loading")) { shown = want; return !screen ? "error.screen" : layout[want] ? "done" : "error.layout"; }
        return (in(b, "showing") || in(b, "blank")) && want != shown ? "view.changed" : nullptr;
    }
    if (b.file != "z-session") return nullptr;
    if (in(b, "parsing")) switch (rnd(6)) { case 0: return "line.empty"; case 1: return "error.unknown"; case 2: b.ask = true; return "command.risky"; default: return "done"; }
    if (in(b, "running") && !b.gdb) switch (rnd(8)) {
        case 6: case 7: return "view.opened";
        case 0: return "error.busy";
        case 1: if (b.peer == Dbg) { b.gdb = true; put(Shell, Dbg, "cmd.gdb"); return nullptr; } return "done";
        case 2: case 3: return "job.started";
        default: return "done";
    }
    return in(b, "printing") && rnd(4) ? "done" : nullptr;
}
void fire(Box& b, const string& ev) {
    if (!b.c || !b.c->running()) return;
    if (&b >= term && &b < term + 2 && ev == "answer.yes" && in(b, "confirming")) b.ask = false;
    b.names.push_back(ev);
    if (b.names.size() > 64) b.names.pop_front();
    b.c->send(b.names.back().c_str());
    for (int n = 0;; ++n) { if (n > 50) die("動作的結果停不下來"); const char* r = result(b); if (!r) break; b.c->send(r); }
    while (!inner.empty()) {
        auto [t, e] = inner.front(); inner.pop_front(); fire(*t, e);
        if (e == "terminal.lost" && !in(term[0], "online") && !in(term[1], "online")) fire(shell, "terminals.none");
    }
}
void start(int id) {
    alive[id] = true; ++gen[id];
    for (int o = 0; o < Count; ++o) seen_gen[id][o] = 0;
    if (id == Dbg) { load(dbg, "z-debugd", Dbg, -1); fire(dbg, "nothing"); }
    if (id == Inp) { keybroken = false; load(inp, "z-inputd", Inp, -1); fire(inp, "nothing"); }
    if (id == Pic) load(pic, "z-chart", Pic, -1);
    if (id == Shell) { inner.clear(); load(shell, "z-shell", Shell, -1); load(term[0], "z-session", Shell, Dbg); load(term[1], "z-session", Shell, Inp); fire(term[0], "nothing"); fire(term[1], "nothing"); }
}
void crash(int id) { if (id == Shell) drop(); alive[id] = false; for (Box* b : {&dbg, &inp, &shell, &pic, &term[0], &term[1]}) if (b->c && b->host == id) b->c = nullptr; }
void look(int id) { // 框架看對方在不在：和通道的先後不一定，但一定看得到最後的結果
    if (id != Shell || !alive[id]) return;
    for (Box& t : term) {
        const int now = alive[t.peer] ? gen[t.peer] : 0; int& old = seen_gen[id][t.peer];
        if (now == old) continue;
        if (old) fire(t, string("peer.down.") + kNames[t.peer]);
        old = now;
        if (now) fire(t, string("peer.up.") + kNames[t.peer]);
    }
}
void deliver(int from, int to) {
    auto& q = ring[from][to];
    if (q.empty() || !alive[to]) return;
    const string ev = q.front(); q.pop_front();
    if (to == Pic) { want = ev.back() - '0'; fire(pic, ev.substr(0, ev.find('#'))); return; }
    if (from == Pic) { if (owner) fire(*owner, ev); return; }
    if (to == Dbg) fire(dbg, ev); else if (to == Inp) fire(inp, ev); else fire(term[from == Dbg ? 0 : 1], ev);
}
void step() {
    Box& t = term[rnd(2)];
    const char* ev[] = {"line.ready", "line.ready", "answer.yes", "answer.no", "key.cancel", "timeout", "job.done", "job.failed", "error.absent"};
    switch (rnd(14)) {
    case 12: if (alive[Pic]) { if (!rnd(12)) { screen = !screen; story.push_back("畫面變了"); if (!screen && (in(pic, "showing") || in(pic, "blank"))) fire(pic, "error.screen"); } else if (in(pic, "showing") || in(pic, "blank")) { layout[shown] = rnd(4); fire(pic, "file.changed"); } else fire(pic, "timeout"); } break;
    case 13: if (in(t, "charting")) { view[&t - term] = rnd(5); fire(t, "view.moved"); } break;
    case 0: case 1: case 2: case 3: deliver(rnd(Count), rnd(Count)); break;
    case 4: case 5: look(Shell); break;
    case 6: { const int id = rnd(Count); if (id == Pic && !owner) break; if (alive[id]) { if (!rnd(6)) { story.push_back(string("當掉 ") + kNames[id]); crash(id); } } else { story.push_back(string("重啟 ") + kNames[id]); start(id); } break; }
    case 7: if (in(dbg, "gdb") && rnd(2)) { story.push_back("GDB 結束"); fire(dbg, "done.invoke.gdb"); } else if (alive[Dbg] && serial && !rnd(20)) { story.push_back("核心收回序列埠"); serial = false; fire(dbg, "console.lost"); } break;
    case 8: if (in(inp, "ready") && !rnd(6)) { keybroken = !rnd(3); story.push_back(keybroken ? "鍵盤壞了" : "鍵盤出錯"); fire(inp, "sources.lost"); } break;
    default: {
        const string e = ev[rnd(9)];
        const bool typed = e == "line.ready" || e.rfind("answer", 0) == 0 || e == "key.cancel"; // 人打的字：終端機可以用才送得進來
        if (e.rfind("job", 0) == 0 || e == "error.absent") { if (!in(t, "working") && !in(t, "cancelling")) break; }
        if (typed && (t.peer == Dbg ? !in(dbg, "text") : !in(inp, "ready"))) break;
        fire(t, e);
    }
    }
}
int main(int, char** argv) {
    dir = argv[1];
    constexpr int kRounds = 20000; int looked = 0;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); inner.clear(); calm = false; serial = rnd(6); keyboard = rnd(6); keybroken = false; screen = rnd(8); drop(); view[0] = 1; view[1] = 2; for (bool& l : layout) l = rnd(4);
        for (auto& a : ring) for (auto& q : a) q.clear();
        for (int i = 0; i < Count; ++i) { alive[i] = false; gen[i] = 0; }
        for (Box* b : {&dbg, &inp, &shell, &pic, &term[0], &term[1]}) b->c = nullptr;
        for (int i = 0, n = rnd(300); i < n; ++i) step();
        calm = true;
        for (int i = 0; i < Count; ++i) if (!alive[i] && (i != Pic || owner)) start(i);
        for (int k = 0; k < 6; ++k) {
            if (in(dbg, "gdb")) fire(dbg, "done.invoke.gdb");
            for (int n = 0; n < 200; ++n) { deliver(rnd(Count), rnd(Count)); if (!rnd(5)) look(Shell); }
            for (Box& t : term) { if (in(t, "working")) fire(t, "job.done"); if (!in(t, "absent")) fire(t, "timeout"); if (in(t, "printing")) fire(t, "done"); }
            fire(pic, "timeout");
        }
        // 看圖：叫起它的那個終端機還在看；畫的是那個人要的那一張；沒有人看就已經收掉
        for (int i = 0; i < 2; ++i) if (in(term[i], "charting")) {
            ++looked;
            if (owner != &term[i] || !pic.c) die("在看圖，z-chart 卻不在");
            if (!screen) die("沒有螢幕還在看圖");
            if (!in(pic, layout[view[i]] ? "showing" : "blank") || shown != view[i]) die("畫的不是要看的那一張");
            fire(term[i], "key.cancel");
        }
        if (owner || pic.c) die("沒有人看，z-chart 還在");
        const bool ok[2] = {in(dbg, "text"), in(inp, "ready")};
        for (int i = 0; i < 2; ++i) if (!in(term[i], ok[i] ? "prompt" : "absent")) die(string(i ? "鍵盤" : "序列埠") + (ok[i] ? "可以用，卻沒有在等命令" : "沒有，卻不是 absent"));
        if (in(shell, "serving") != (ok[0] || ok[1])) die("主圖和終端機對不上");
    }
    printf("命令列流程 %d 輪，都對得上；走過 %zu 個 state；最後還在看流程圖的 %d 輪\n", kRounds, seen.size(), looked);
    for (const char* f : {"z-shell", "z-session", "z-chart"}) { Box b; load(b, f, Shell, Dbg); inner.clear(); for (int k = 1; k < b.c->state_count(); ++k) if (!seen.count(string(f) + "." + b.c->state_id(k))) printf("  沒走到 %s.%s\n", f, b.c->state_id(k)); }
}
