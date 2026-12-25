// 登入放在一起跑：z-logind（主圖和三份 z-login：序列埠、鍵盤、網路）、z-userd。z-shell 每個登入的人一份，這裡只記它在不在、終端機接給誰。
// 隨機當掉（z-userd、z-shell、z-logind、送字的那支）、斷線、打錯密碼、鎖定、登出、換人、漏掉 event。
// 隨時檢查：沒有核對過就拿不到別人的 z-shell；換人、斷線以後要重新登入；帳號檔壞了不會變成「可以建第一個」；只有本機能建第一個帳號。
// 安靜下來後檢查：能用的終端機都登入得了，不能用的都放開。
#include <zeton/scxml/arena.h>
#include <zeton/scxml/chart.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

std::mt19937 rng(9);
unsigned rnd(unsigned n) { return rng() % n; }
bool calm;
bool bad(unsigned n) { return !calm && !rnd(n); }
string dir;
std::vector<string> story;
std::set<string> seen;
std::map<string, string> texts;
enum { Serial, Keyboard, Remote, Terms };
constexpr int kUsers = 3; // 0 = 管理者
struct Box { string file; int id = -1; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> names; int fresh = 0; int typed = -1; bool right = false; int who = -1; };
Box top, term[Terms], user;
struct Shell { bool made = false, up = false; int lost = 0; std::set<int> given; } shell[kUsers]; // 每個人的 z-shell：z-init 開的；given = 它以為接著它的終端機
enum File { None, Good, Damaged } file; // 帳號檔
bool data_ok, dev_auto;                 // 資料分區在不在；開發版的序列埠不用登入
int source[Terms];                      // 終端機：0 沒有、1 暫時不行、2 可以
std::deque<string> to_login[Terms];     // 送字的那支 → z-login
std::deque<std::pair<Box*, string>> inner;
struct Box; void fire(Box& b, const string& ev);

[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str());
    for (size_t i = story.size() > 40 ? story.size() - 40 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : {&top, &term[0], &term[1], &term[2], &user}) if (b->c) { printf("  [%s %d 是誰 %d]", b->file.c_str(), b->id, b->who); for (int k = 1; k < b->c->state_count(); ++k) if (b->c->state_id(k) && b->c->is(b->c->state_id(k))) printf(" %s", b->c->state_id(k)); printf("\n"); }
    exit(1);
}
bool in(const Box& b, const char* s) { return b.c && b.c->is(s); }
const char* kTerm[] = {"term.none", "term.gone", "term.ready"};
void say(int t) { if (calm || rnd(15)) to_login[t].push_back(kTerm[source[t]]); }
void on_send(void* x, int, const char* ev, const char* to) {
    Box& b = *static_cast<Box*>(x);
    if (!strcmp(to, "#_parent")) { inner.push_back({&top, ev}); return; }
    if (!strcmp(to, "#_peer")) { if (!calm && !rnd(15)) return; say(b.id); return; }
    if (!strcmp(to, "#_session")) {
        if (!strcmp(ev, "term.ready")) { if (b.who < 0 || !b.right) die("沒有核對過就把終端機交出去"); shell[b.who].given.insert(b.id); }
        else for (Shell& s : shell) s.given.erase(b.id); // 收回：由 z-logind 直接收走字的佇列，不靠 event
        return;
    }
    die(string("不認得 ") + to);
}
void load(Box& b, const char* f, int id) {
    b.file = f; b.id = id; b.who = b.typed = -1; b.right = false;
    string& s = texts[f];
    if (s.empty()) { std::ifstream i(dir + "/next/" + f + ".scxml"); if (!i) i.open(dir + "/" + f + ".scxml"); std::stringstream q; q << i.rdbuf(); s = q.str(); }
    if (!b.mem) b.mem.reset(new uint64_t[1 << 13]);
    std::fill(b.mem.get(), b.mem.get() + (1 << 13), 0);
    b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), size_t(8) << 13, 0};
    b.c = Chart::create(b.arena);
    b.names.clear(); b.fresh = 1;
    Hooks h; h.ctx = &b; h.send = on_send;
    h.on_enter = [](void* p, int, const char* s) {
        Box& b = *static_cast<Box*>(p); b.fresh = 1; seen.insert(b.file + "." + s);
        if (b.file == "z-login" && (!strcmp(s, "asking") || !strcmp(s, "offline") || !strcmp(s, "absent"))) { b.who = -1; b.right = false; } // 忘掉上一個人
    };
    const char* err = nullptr;
    if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) printf("%s 讀不懂：%s\n", f, err), exit(1);
    b.c->start();
}
string result(Box& b) {
    if (&b == &user) {
        if (in(b, "loading")) return !data_ok ? "error.absent" : file == None ? "error.none" : file == Damaged ? "error.damaged" : "done";
        if (in(b, "saving")) { if (!data_ok || bad(5)) return "error.write"; file = Good; return "done"; }
        return "";
    }
    if (b.file != "z-login") return "";
    if (in(b, "asking") && dev_auto && b.id == Serial) { b.who = 0; b.right = true; return "login.auto"; }
    if (in(b, "checking")) { // 對 z-userd 的 Call
        if (!user.c || bad(8)) return bad(2) ? "" : "error.absent";
        if (in(user, "empty")) return b.id == Remote ? "error.denied" : "error.empty";
        if (!in(user, "ready")) return "error.absent";
        if (b.typed < 0) return "error.denied";
        b.who = b.typed; b.right = true;
        return "done";
    }
    if (in(b, "creating")) {
        if (b.id == Remote) die("從網路建了第一個帳號");
        if (file == Damaged) die("帳號檔壞了，卻可以建第一個帳號");
        if (!user.c || !in(user, "empty")) return "error.busy";
        if (bad(4)) return "key.cancel";
        fire(user, "accounts.changed");
        if (file != Good) return "error.write"; // 存好了才算建好
        b.who = 0; b.right = true;
        return "done";
    }
    if (in(b, "starting")) { Shell& s = shell[b.who]; if (!s.made) { if (bad(6)) return "error.full"; s.made = s.up = true; s.lost = 0; } return s.up ? "session.up" : ""; }
    if (in(b, "resuming")) { Shell& s = shell[b.who]; return !s.made ? "session.ended" : s.up ? "session.up" : ""; }
    if (in(b, "using")) { Shell& s = shell[b.who]; return !s.made ? "session.ended" : !s.up ? "session.down" : ""; }
    return "";
}
void fire(Box& b, const string& ev) {
    if (!b.c || !b.c->running()) return;
    if (ev == "session.lock" || ev == "session.ended" || ev == "term.gone" || ev == "term.none") b.right = false; // 之後要重新核對
    b.names.push_back(ev); if (b.names.size() > 64) b.names.pop_front();
    b.c->send(b.names.back().c_str());
    for (int n = 0; b.fresh; ++n) { if (n > 60) die("動作停不下來"); b.fresh = 0; const string r = result(b); if (!r.empty()) { b.names.push_back(r); b.c->send(b.names.back().c_str()); } }
}
void run() { while (!inner.empty()) { auto [b, e] = inner.front(); inner.pop_front(); fire(*b, e); if (e == "terminal.lost" && !in(term[0], "online") && !in(term[1], "online") && !in(term[2], "online")) fire(top, "terminals.none"); } }
void sessions(const string& ev, int who) { for (Box& t : term) if (t.c && t.who == who && (in(t, "using") || in(t, "resuming") || in(t, "starting"))) fire(t, ev); run(); }
void start_logind() { inner.clear(); load(top, "z-logind", -1); for (int i = 0; i < Terms; ++i) { to_login[i].clear(); load(term[i], "z-login", i); fire(term[i], "nothing"); } run(); }
void start_userd() { load(user, "z-userd", -1); fire(user, "nothing"); }
void check() {
    for (Box& t : term) if (in(t, "using") && !shell[t.who].up) die("他的 z-shell 不在，卻還算使用中");
    for (int w = 0; w < kUsers; ++w) for (int t : shell[w].given) if (!term[t].c || term[t].who != w || !in(term[t], "using")) die("終端機接到別人的 z-shell，或沒有登入還接著");
}
void deliver(int t) { if (to_login[t].empty()) return; const string e = to_login[t].front(); to_login[t].pop_front(); fire(term[t], e); run(); }
void type(int t, int who, bool right) { if (!in(term[t], "asking") || source[t] != 2) return; term[t].typed = right ? who : -1; fire(term[t], "login.entered"); run(); }
void step() {
    const int t = rnd(Terms), w = rnd(kUsers); Box& b = term[t];
    switch (rnd(15)) {
    case 0: case 1: case 2: deliver(t); break;
    case 3: case 4: type(t, w, rnd(3)); break;
    case 5: if (!rnd(3)) { source[t] = t == Remote ? 1 + rnd(2) : rnd(3); story.push_back("終端機 " + std::to_string(t) + " → " + kTerm[source[t]]); say(t); } break;
    case 6: case 7: if (!rnd(2)) { fire(b, "timeout"); run(); } break;
    case 8: if (in(b, "using")) { story.push_back("鎖定 " + std::to_string(t)); fire(b, "session.lock"); run(); } break;
    case 9: if (shell[w].made && shell[w].up && !rnd(3)) { story.push_back("z-shell 當掉 " + std::to_string(w)); shell[w].up = false; sessions("session.down", w); } break;
    case 10: if (shell[w].made && !shell[w].up) { shell[w].up = true; sessions("session.up", w); } break;
    case 11: if (shell[w].made && !rnd(4)) { story.push_back("登出 " + std::to_string(w)); shell[w] = Shell{false, false, 0, shell[w].given}; sessions("session.ended", w); } break;
    case 12: if (!rnd(6)) { story.push_back("z-logind 當掉"); for (Shell& s : shell) s.given.clear(); start_logind(); } else if (!rnd(4)) { story.push_back("送字的當掉 " + std::to_string(t)); to_login[t].clear(); fire(b, "peer.down.x"); fire(b, "peer.up.x"); run(); } break;
    case 13: if (!rnd(3)) start_userd(); else { fire(user, "timeout"); if (in(user, "ready") && !rnd(3)) fire(user, "accounts.changed"); } run(); break;
    default: if (!rnd(6)) { data_ok = !data_ok; story.push_back(data_ok ? "資料分區掛上" : "資料分區不見"); } else if (!rnd(20) && file == Good) { file = Damaged; story.push_back("帳號檔壞了"); start_userd(); } else if (file == Damaged && data_ok && !rnd(4)) { file = Good; fire(user, "cmd.reload"); }
    }
    check();
}
int main(int, char** argv) {
    dir = argv[1];
    constexpr int kRounds = 10000;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); calm = false; file = rnd(3) ? Good : None; data_ok = rnd(4); dev_auto = !rnd(5);
        for (Shell& s : shell) s = Shell{};
        for (int& s : source) s = rnd(3);
        start_userd(); start_logind();
        for (int i = 0, n = rnd(400); i < n; ++i) step();
        calm = true; data_ok = true;
        const int gone = rnd(6) ? -1 : int(rnd(kUsers)); // 這個人的 z-shell 一直當掉，z-init 放棄了
        if (gone >= 0 && shell[gone].made) { shell[gone].up = false; sessions("session.down", gone); }
        if (file == Damaged) { file = Good; fire(user, "cmd.reload"); }
        for (int k = 0; k < 12; ++k) {
            fire(user, "timeout"); run();
            for (int w = 0; w < kUsers; ++w) if (shell[w].made && w != gone) { shell[w].up = true; sessions("session.up", w); }
            for (int t = 0; t < Terms; ++t) { if (!in(term[t], "using") || k < 3) { fire(term[t], "timeout"); run(); } while (!to_login[t].empty()) deliver(t); if (source[t] == 1) { say(t); deliver(t); } if (!in(term[t], "using")) type(t, t, true); }
            check();
        }
        for (int t = 0; t < Terms; ++t) if (in(term[t], "resuming")) die("一直等一支不會回來的 z-shell"); else if (gone >= 0 && source[t] == 2 && !in(term[t], "using")) continue; else if (!in(term[t], source[t] == 2 ? (t == Remote && in(user, "empty") ? "online" : "using") : source[t] == 1 ? "offline" : "absent")) die("終端機 " + std::to_string(t) + " 的狀態不對");
        if (!in(user, "ready") && !(in(user, "empty") && source[Keyboard] != 2 && (source[Serial] != 2 || dev_auto))) die("z-userd 沒有好");
        const bool any = source[0] == 2 || source[1] == 2 || source[2] == 2;
        if (in(top, "serving") != any) die("主圖和終端機對不上");
    }
    printf("登入流程 %d 輪，都對得上；走過 %zu 個 state\n", kRounds, seen.size());
    for (const char* f : {"z-logind", "z-login", "z-userd"}) { Box b; load(b, f, 0); inner.clear(); for (int k = 1; k < b.c->state_count(); ++k) if (!seen.count(string(f) + "." + b.c->state_id(k))) printf("  沒走到 %s.%s\n", f, b.c->state_id(k)); }
}
