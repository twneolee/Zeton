// 桌面（A11a）：z-win、每個視窗一份 z-window、z-ask，z-desk，z-appd、每支程式一份 z-app，z-fontd，z-inputd（next/），和現有的 z-login。
// 隨機登入、鎖定、登出、開程式、按同意、關視窗、存檔、強制結束、每一支當掉、z-gfx 當掉、螢幕不見、漏掉 event。
// 隨時檢查：沒登入就看不到桌面、按鍵不會給視窗；沒同意過的程式不會跑；看不到的時候不能按同意；還沒存的不會被自動殺掉；登出成功時一支程式都不剩。
// 安靜下來後：鍵盤在對的地方、沒有卡住的、同意的都有結果、視窗和程式對得上，再從頭登入、開兩支、鎖定、登出一次。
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

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 5);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen, expected;
std::vector<string> story;
bool calm;
struct Ev { string e; int n = 0; };
struct Box { string name, file; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<Ev> todo; bool fresh = false; int id = 0, arg = 0; };
using P = std::unique_ptr<Box>;
struct App { P chart, window; int kind = 0; bool alive = false, unsaved = false, asking = false, hung = false, killed = false, consent = false; int request = 0; };
std::map<int, App> apps; int nextid;
P win, ask, desk, appd, font, input, login;
bool member, gfx, screen, files; int fontbad;       // member：登入頁；gfx：z-gfx 在不在；screen：有沒有螢幕
std::set<int> granted;                              // 同意過的種類（存在磁碟上）
std::map<int, bool> answers;                        // z-ask 記得的答案（z-win 當掉就沒有）
std::deque<int> askq; int asked, askshown, content[4], nextreq;      // 正在問哪一件、畫面上寫的是哪一版
int round_, quitround, keptround; bool session; long total[8]; int lease;

bool in(const P& b, const char* s) { return b && b->c && b->c->is(s); }
string where(const Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
std::vector<Box*> all() { std::vector<Box*> v; for (P* p : {&win, &ask, &desk, &appd, &font, &input, &login}) if (*p) v.push_back(p->get()); for (auto& [i, a] : apps) { if (a.chart) v.push_back(a.chart.get()); if (a.window) v.push_back(a.window.get()); } return v; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str()); for (size_t i = story.size() > 70 ? story.size() - 70 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : all()) printf("  [%s]%s\n", b->name.c_str(), where(*b).c_str());
    for (auto& [i, a] : apps) printf("  程式 %d：活 %d 沒存 %d 問 %d 卡 %d 同意 %d\n", i, a.alive, a.unsaved, a.asking, a.hung, a.consent);
    printf("  登入 %d gfx %d 螢幕 %d 正在問 %d\n", member, gfx, screen, asked); exit(1);
}
void post(const P& b, const string& e, int n = 0) { if (b) b->todo.push_back({e, n}); }
void lossy(const P& b, const string& e, int n = 0) { if (calm || rnd(12)) post(b, e, n); }
void out(void* x, int, const char* e, const char* t) {
    Box& b = *static_cast<Box*>(x); const string to = t, ev = e;
    if (to == "#_parent") { if (b.file == "z-window") post(win, ev, b.id); if (b.file == "z-app") post(appd, ev, b.id); return; }
    if (to == "#z-inputd") return lossy(input, ev);
    if (to == "#z-win") { if (ev == "app.withdraw") { std::erase(askq, apps[b.id].request); if (asked == apps[b.id].request) post(ask, ev); return; } return lossy(win, ev, b.id); }
    if (to == "#z-desk") return lossy(desk, ev, ev.starts_with("appd.") ? quitround : b.id);
    if (ev == "desk.quit" && !b.arg) { b.arg = 1; ++round_; }      // 新的一次登出，編號加一
    if (to == "#z-appd") { if (b.file == "z-window") { if (auto it = apps.find(b.id); it != apps.end()) { it->second.killed = true; lossy(it->second.chart, ev); } return; } return lossy(appd, ev, ev == "desk.open" ? int(rnd(4)) : round_); }
    if (to == "#_requester") { for (auto& [i, a] : apps) if (a.request == b.arg && a.chart) lossy(a.chart, ev); return; }
    if (to == "#_client") {
        auto it = apps.find(b.id); if (it == apps.end() || !it->second.alive || it->second.hung) return; App& a = it->second;
        if (a.unsaved) { a.asking = true; lossy(b.file == "z-window" ? a.window : a.chart, "client.asking"); }
        else { a.alive = false; post(a.chart, "client.exit"); post(a.window, "client.gone"); } return;
    }
    if (b.file == "z-login") { if (to == "#_peer") return lossy(win, ev); if (to == "#_session") return lossy(desk, ev); return; }
    if (to == "#_terminal" && b.file != "z-inputd") return lossy(login, ev);
}
P make(const string& file, int id = 0) {
    P p = std::make_unique<Box>(); Box& b = *p; b.file = file; b.name = file + (id ? std::to_string(id) : ""); b.id = id;
    string& s = texts[file]; if (s.empty()) { std::ifstream f(dir + "/next/" + file + ".scxml"); if (!f) f.open(dir + "/" + file + ".scxml"); std::stringstream q; q << f.rdbuf(); s = q.str(); }
    constexpr size_t kMem = 64 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8); b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), kMem, 0}; b.c = Chart::create(b.arena);
    Hooks h; h.ctx = &b; h.send = out;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; b.fresh = true; seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); };
    const char* err = nullptr; if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    if (file != "z-login" && file != "z-inputd") for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(file + "." + b.c->state_id(k));
    b.c->start(); return p;
}
bool bad(unsigned n) { return !calm && !rnd(n); }
bool visible() { return gfx && screen && member && (in(win, "using") || in(win, "secure")); }
void gone(App& a) { a.alive = a.asking = false; post(a.window, "client.gone"); }
void act(Box& b) {
    b.fresh = false; auto say = [&](const char* e) { b.todo.push_back({e, 0}); }; auto is = [&](const char* s) { return b.c->is(s); };
    if (b.file == "z-login") {      // 只有登入這個畫面用得到的
        if (const bool was = member; (member = is("using") || is("resuming")) != was && win) win->fresh = true;     // 登入頁變了
        if (is("starting")) { if (!session) { session = true; desk = make("z-desk"); } say("session.up"); }
        if (is("checking")) say(bad(5) ? "error.denied" : "done"); if (is("denied") && calm) say("timeout"); return;
    }
    if (b.file == "z-win") {
        if (is("connecting")) say(!screen ? "error.screen" : !gfx ? "error.absent" : "done");
        if (is("restoring")) { say(bad(9) ? "error.damaged" : "done"); }
        if (is("adopt")) say(member ? "user.known" : "user.unknown");
        if ((is("using") || is("secure") || is("locking")) && !member) say("user.unknown"); if (is("locked") && member) say("user.known");
        if (is("blind") && gfx) say("screen.back");
        for (auto& [i, a] : apps) if (is("running") && a.alive && !a.window) a.window = make("z-window", i);   // 接手，或新開的
        if (!is("using")) post(ask, "screen.hidden"); else post(ask, "screen.seen"); return;
    }
    if (b.file == "z-ask") {
        if (is("idle")) { asked = 0; if (askq.empty()) return; const int r = askq.front(); askq.pop_front(); b.arg = r; if (answers.count(r)) say(answers[r] ? "request.accepted" : "request.refused"); else { asked = r; say("request.new"); } }
        if (is("held") && visible()) say("screen.seen");
        if (is("showing") || is("listening")) { if (!visible()) say("screen.hidden"); }
        if (is("held") || is("showing") || is("listening")) { bool here = false; for (auto& [i, a] : apps) here |= a.request == asked; if (!here) say("request.gone"); }
        if (is("showing")) askshown = content[asked % 4];
        if (is("checking")) { bool here = false; for (auto& [i, a] : apps) here |= a.request == asked; say(!here ? "request.gone" : askshown != content[asked % 4] ? "request.changed" : "request.same"); }
        if (is("accepted")) { if (!answers.count(b.arg)) { if (askshown != content[asked % 4]) die("同意的和要的不一樣"); answers[b.arg] = true; ++total[2]; } say("done"); }
        if (is("refused")) { answers[b.arg] = false; say("done"); } return;
    }
    if (b.file == "z-desk") { if (is("loading")) say(files && !bad(9) ? "done" : "error.absent"); if (!is("leaving")) b.arg = 0; return; }
    if (b.file == "z-appd") {
        if (is("loading")) say(files && !bad(9) ? "done" : "error.absent");
        if (is("closing")) { lease = 4; if (apps.empty()) say("apps.none"); for (auto& [i, a] : apps) post(a.chart, "quit.wanted"); }
        else for (auto& [i, a] : apps) post(a.chart, "quit.cancelled"); return;
    }
    if (b.file == "z-fontd") { if (is("loading")) say(!files ? "error.absent" : fontbad == 2 ? "error.font" : bad(6) ? "font.next" : "done"); return; }
    if (b.file == "z-app") {
        App& a = apps[b.id];
        if (is("checking")) say(bad(12) ? "error.absent" : granted.count(a.kind) ? "done" : "rights.wanted");
        if (is("asking") && !a.request) { a.request = ++nextreq; content[a.request % 4] = int(rnd(100)); }
        if (is("starting")) { if (!granted.count(a.kind) && !a.consent) die("沒同意就開"); if (bad(9)) say("error.memory"); else { a.alive = true; ++total[0]; if (win && in(win, "running") && !a.window) a.window = make("z-window", b.id); say("client.ready"); } }
        if (is("quitting") && !a.alive) say("client.exit");
        if (is("failed")) { gone(a); say("done"); }
        if (is("ending")) { if (a.alive && a.unsaved && !a.hung && !a.killed && !is("starting")) die("還沒存就被收掉"); if (bad(9)) say("error.busy"); else { gone(a); say("done"); } } return;
    }
}
void sweep() {
    for (int n = 0;; ++n) {
        if (n > 5000) die("停不下來"); bool more = false;
        for (Box* b : all()) if (b->fresh) { act(*b); more = true; break; } else if (!b->todo.empty()) {
            Ev e = b->todo.front(); b->todo.pop_front(); more = true;
            if (e.e == "app.ask") { const int r = apps.count(e.n) ? apps[e.n].request : 0; bool dup = r == asked; for (int q : askq) dup |= q == r; if (r && !dup && in(win, "running")) { askq.push_back(r); if (in(ask, "idle")) ask->fresh = true; } }
            if (e.e == "ask.accepted" && b->file == "z-app") apps[b->id].consent = true, granted.insert(apps[b->id].kind);
            if (e.e.starts_with("appd.") && e.n != round_) break;                      // 舊的那一次
            if (e.e == "desk.open" && in(appd, "serving") && apps.size() < 3) { const int id = ++nextid; apps[id].kind = e.n; apps[id].chart = make("z-app", id); }
            if (e.e == "desk.quit" && in(appd, "serving")) { quitround = e.n; b->todo.push_front({keptround == e.n ? "quit.kept" : "quit.wanted", 0}); }
            if (e.e == "desk.quit") lease = 4;
            if (e.e == "app.kept" && in(appd, "closing")) keptround = quitround;
            if (e.e == "win.keys" && b->file == "z-inputd") b->arg = 3;
            story.push_back("  " + b->name + " : " + e.e); b->c->send(e.e.c_str());
            if (e.e == "app.ended") { apps.erase(e.n); if (in(appd, "closing") && apps.empty()) post(appd, "apps.none"); }
            if (e.e == "window.closed" && apps.count(e.n)) { App& a = apps[e.n]; a.window.reset(); if (a.alive && in(win, "running")) a.window = make("z-window", e.n); }
            break;
        }
        if (more) continue;
        if (in(desk, "end")) { if (!apps.empty()) die("登出了還有程式"); ++total[1]; desk.reset(); session = false; post(login, "session.ended"); more = true; }
        for (auto it = apps.begin(); it != apps.end();) if (!it->second.chart) it = apps.erase(it); else ++it;
        if (!more) return;
    }
}
void check() {
    if ((in(win, "using") || in(win, "secure")) && !member) die("沒登入卻看得到桌面");
    if (in(win, "running") && !in(win, "blind") && !gfx) die("看不到了還在收按鍵"); if (in(win, "running") && !screen) die("沒有螢幕還在畫");
    if ((in(ask, "showing") || in(ask, "listening")) && !visible()) die("看不到卻在問人");
    if (!win && input && in(input, "desktop")) die("z-win 不在，鍵盤沒有還回來"); if (in(desk, "active") && !login) die("z-logind 不在，桌面還開著");
    for (auto& [i, a] : apps) if (a.window && !a.alive) die("程式沒了，視窗還在");
    for (auto& [i, a] : apps) if (a.alive && !granted.count(a.kind)) die("沒同意過的程式在跑");
}
void look() {      // 過一陣子就再看一次服務頁
    if (ask) ask->fresh |= !in(ask, "idle") || !askq.empty(); if (in(win, "running")) win->fresh = true; if (desk && in(desk, "leaving") && !appd) post(desk, "peer.down.z-appd"); }
void fire(const P& b, const string& e, int n = 0) { if (!b) return; story.push_back(b->name + " <- " + e); post(b, e, n); sweep(); check(); }
void crash(int k) {
    static const char* N[] = {"z-win", "z-desk", "z-appd", "z-fontd", "z-inputd", "z-logind"}; story.push_back(string(N[k]) + " 當掉"); ++total[3];
    if (k == 0) { win.reset(); ask.reset(); answers.clear(); askq.clear(); asked = 0; for (auto& [i, a] : apps) a.window.reset(); post(input, "peer.down.z-win"); post(login, "peer.down"); }
    if (k == 1 && desk) { desk.reset(); post(login, "session.down"); }
    if (k == 2) { appd.reset(); for (auto& [i, a] : apps) { a.chart.reset(); gone(a); } if (win) for (auto& [i, a] : apps) if (a.window) a.window.reset(); apps.clear(); post(desk, "peer.down.z-appd"); }
    if (k == 3) { font.reset(); post(win, "peer.down.z-fontd"); }
    if (k == 4) input.reset();
    if (k == 5) { login.reset(); member = false; if (win) win->fresh = true; post(desk, "peer.down.z-logind"); }
    sweep(); check();
}
void begin() {
    if (!input) input = make("z-inputd"), post(input, "source.ready"); if (!win) { win = make("z-win"); ask = make("z-ask"); post(login, "peer.up"); post(font, "peer.up.z-win"); }
    if (!login) login = make("z-login"); if (!appd) appd = make("z-appd"); if (!font) font = make("z-fontd"); if (session && !desk) { desk = make("z-desk"); post(login, "session.up"); } sweep(); check();
}
void tick(Box* b) {      // 時間到。只有真的設了計時的 state
    if (b->file == "z-window" && b->c->is("shown")) { App& a = apps[b->id]; if (a.hung) { b->todo.push_back({"client.stuck", 0}); sweep(); } return; }
    if (b->file == "z-window" && b->c->is("stuck")) { if (!apps[b->id].hung) { b->todo.push_back({"client.answered", 0}); sweep(); } return; }
    if (b->file == "z-inputd" && b->c->is("desktop") && --b->arg < 0) { b->todo.push_back({"limit", 0}); sweep(); return; }
    if (b->file == "z-appd" && b->c->is("closing") && --lease > 0) return;
    if (b->file == "z-login" && b->c->is("creating")) return;
    if (b->file == "z-win" && (b->c->is("running")) && !b->c->is("locking")) b->fresh = true;     // 再看一次登入頁
    if (b->file == "z-window" && b->c->is("saving")) return;
    if (b->file == "z-app" && (b->c->is("saving") || b->c->is("starting"))) return;
    if (b->file == "z-app" && b->c->is("quitting") && !apps[b->id].hung && calm) { b->todo.push_back({apps[b->id].asking ? "client.asking" : "timeout", 0}); sweep(); return; }
    b->todo.push_back({"timeout", 0}); story.push_back(b->name + " <- timeout"); look(); sweep(); check();
}
void answer(App& a, bool keep) {   // 人回答「要不要存」
    if (!a.alive || !a.asking || a.hung) return; a.asking = false; if (keep) { post(a.chart, "client.kept"); post(a.window, "client.kept"); } else { a.unsaved = false; a.alive = false; post(a.chart, "client.exit"); post(a.window, "client.gone"); } sweep(); check();
}
void key(int k) {      // 人做的事：只有看得到才按得到
    if (!gfx || !screen || !win) return;
    if (in(win, "locked") && in(login, "asking")) { fire(login, "login.entered"); return; }
    if (!in(win, "using") && !in(win, "secure")) return; if (!member) die("沒登入卻收得到按鍵");
    if (in(ask, "listening")) { if (k % 3 == 0) { if (!calm && !rnd(5)) ++content[asked % 4]; fire(ask, "answer.yes"); } else if (k % 3 == 1) fire(ask, "answer.no"); return; }
    if (in(win, "secure")) { fire(win, k % 3 == 0 ? "key.lock" : k % 3 == 1 ? "choice.logout" : "key.cancel"); return; }
    App* a = apps.empty() ? nullptr : &std::next(apps.begin(), rnd(apps.size()))->second; const P& w = a ? a->window : desk;
    switch (k % 14) {
        case 0: fire(win, "key.lock"); break; case 1: fire(win, "key.secure"); break;
        case 2: case 3: case 4: if (in(desk, "active")) fire(desk, "item.opened"); break;
        case 5: if (in(desk, "active")) fire(desk, "key.menu"); break; case 6: if (in(desk, "finding")) fire(desk, "item.chosen"); break;
        case 7: if (in(desk, "active") && !rnd(3)) fire(desk, "choice.logout"); break; case 8: if (in(desk, "leaving")) fire(desk, "choice.cancel"); break;
        case 9: if (a && w) fire(w, "window.shut"); break; case 10: if (a && in(w, "stuck")) fire(w, "kill.chosen"); break;
        case 11: if (a && w) fire(w, "window.shrunk"); break; case 12: if (a && w) fire(w, rnd(2) ? "window.raised" : "window.lowered"); break;
        case 13: if (a) answer(*a, rnd(2)); break;
    }
}
int main(int, char** argv) {
    dir = argv[1]; const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 10000;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); for (P* p : {&win, &ask, &desk, &appd, &font, &input, &login}) p->reset(); apps.clear(); granted.clear(); answers.clear(); askq.clear();
        calm = member = session = false; asked = 0; keptround = quitround = round_ = 0; gfx = rnd(5); screen = rnd(12); files = rnd(4); fontbad = 0; begin();
        for (int n = 0, k = rnd(400); n < k; ++n) switch (rnd(12)) {
            case 0: case 1: case 2: case 3: case 4: key(rnd(42)); break;
            case 5: if (!rnd(6)) crash(rnd(6)); break;
            case 6: begin(); break;
            case 7: if (!rnd(5)) { gfx = !gfx; fire(win, gfx ? "peer.up.z-gfx" : "peer.down.z-gfx"); look(); sweep(); } break;
            case 8: if (!rnd(12)) { screen = !screen; if (!screen) fire(win, "error.screen"); } else if (!rnd(4)) files = !files; else if (!rnd(6)) { fontbad = rnd(3); fire(font, "file.changed"); } break;
            case 9: if (!apps.empty()) { auto& [i, a] = *std::next(apps.begin(), rnd(apps.size())); if (!a.alive) break; switch (rnd(6)) { case 0: a.unsaved = true; break; case 1: a.hung = !a.hung; break; case 2: a.asking = false; gone(a); post(a.chart, "client.fault"); sweep(); break; case 3: if (!a.asking && !a.unsaved) { gone(a); post(a.chart, "client.exit"); sweep(); } break; default: if (!a.hung) fire(a.window, "client.picture"); } } break;
            default: { auto v = all(); Box* b = v[rnd(v.size())]; tick(b); }
        }
        calm = gfx = screen = files = true; fontbad = 0; for (auto& [i, a] : apps) a.hung = false; begin(); fire(font, "file.changed");
        auto settle = [&](int n) { while (n--) { std::vector<string> v; for (Box* b : all()) v.push_back(b->name); for (auto& s : v) for (Box* b : all()) if (b->name == s) { if (b->file == "z-ask" && b->c->is("listening")) break; tick(b); break; } } };
        settle(12);
        if (!in(input, "desktop")) die("鍵盤沒有給 z-win"); if (!in(win, "locked") && !in(win, "using") && !in(win, "secure")) die("z-win 沒有好"); if (!in(font, "serving")) die("字型沒有好");
        if (in(win, "secure")) fire(win, "key.cancel"); for (int k = 0; k < 9 && !in(win, "using"); ++k) { key(0); settle(2); } if (!in(win, "using")) die("登入不了");
        for (int k = 0; k < 9; ++k) { if (in(ask, "listening")) fire(ask, "answer.yes"); settle(2); }
        if (in(ask, "listening") || in(ask, "held") || !askq.empty()) die("有一件沒有問完");
        if (in(desk, "leaving")) { fire(desk, "choice.cancel"); settle(3); } if (!in(desk, "active") || !in(appd, "serving")) die("桌面沒有好");
        for (auto& [i, a] : apps) { if (in(a.chart, "asking") || in(a.chart, "ending") || in(a.chart, "failed")) die("有一支程式卡著"); if (in(a.chart, "running") && (!a.alive || !a.window)) die("程式和視窗對不上"); }
        while (apps.size() < 2) { const size_t was = apps.size(); fire(desk, "item.opened"); for (int k = 0; k < 4; ++k) { if (in(ask, "listening")) fire(ask, "answer.yes"); settle(1); } if (apps.size() <= was) die("程式開不起來"); }
        fire(win, "key.lock"); settle(2); if (!in(win, "locked") || !in(desk, "waiting")) die("鎖不住"); if (apps.size() < 2) die("鎖定時程式不見了"); key(0); settle(3); if (!in(win, "using") || !in(desk, "active")) die("鎖定後回不來");
        apps.begin()->second.unsaved = true; const long was = total[1]; fire(desk, "choice.logout"); settle(2); if (total[1] != was || !apps.begin()->second.alive) die("還沒存就登出了");
        answer(apps.begin()->second, true); settle(3); if (!in(desk, "active") || !in(appd, "serving")) die("說不關了卻還在登出");
        if (apps.empty()) die("說不關的不見了"); fire(desk, "choice.logout"); settle(2); for (int k = 0; k < 6; ++k) { for (int i = 0; i < 4; ++i) for (auto& [q, a] : apps) if (a.asking) { answer(a, false); break; } settle(1); }
        if (total[1] == was || !apps.empty() || !in(win, "locked") || !in(login, "asking")) die("登出沒有做完");
        // 照順序再做一遍：每一種操作都要有該有的結果
        auto must = [&](bool ok, const char* why) { if (!ok) die(why); };
        auto open1 = [&](bool menu) { if (menu) { fire(desk, "key.menu"); must(in(desk, "finding"), "選單打不開"); fire(desk, "key.cancel"); must(in(desk, "desktop"), "選單關不掉"); fire(desk, "key.menu"); fire(desk, "item.chosen"); must(in(desk, "desktop"), "選了選單沒有收起來"); } else fire(desk, "item.opened");
            must(!apps.empty(), "按了沒有開"); for (int k = 0; k < 3; ++k) { if (in(ask, "listening")) fire(ask, "answer.yes"); settle(1); } return apps.rbegin()->first; };
        key(0); settle(3); int id = open1(true); auto W = [&]() -> P& { return apps[id].window; }; auto A = [&]() -> P& { return apps[id].chart; };
        must(in(W(), "front"), "視窗沒有出現"); fire(W(), "window.lowered"); must(in(W(), "back"), "換不到後面"); fire(W(), "window.raised"); must(in(W(), "front"), "換不到前面"); fire(W(), "window.shrunk"); must(in(W(), "hidden"), "縮不起來"); fire(W(), "window.raised"); must(in(W(), "front"), "縮起來回不來"); fire(W(), "window.lowered"); fire(W(), "window.shrunk"); must(in(W(), "hidden"), "在後面縮不起來"); fire(W(), "window.raised");
        apps[id].unsaved = true; fire(W(), "window.shut"); must(in(W(), "saving"), "沒有問要不要存"); answer(apps[id], true); must(in(W(), "shown"), "說不關了，視窗沒有回來");
        apps[id].hung = true; fire(W(), "window.shut"); settle(1); must(in(W(), "stuck"), "沒有回答卻不說"); fire(W(), "client.asking"); must(in(W(), "saving"), "慢的程式在問，沒有理它"); fire(W(), "client.stuck"); must(in(W(), "stuck"), "存到一半卡住卻不說"); fire(W(), "client.kept"); must(in(W(), "shown"), "慢的程式說不關了，沒有理它"); settle(1); must(in(W(), "stuck"), "卡住了卻不說"); apps[id].hung = false; settle(1); must(in(W(), "shown"), "又動了卻還說沒有回應");
        fire(win, "key.secure"); must(in(win, "secure"), "Ctrl+Alt+Del 沒有用"); fire(win, "key.cancel"); must(in(win, "using"), "回不去"); fire(win, "key.secure"); fire(win, "key.lock"); settle(1); must(in(win, "locked"), "在真的畫面鎖不住"); key(0); settle(3);
        fire(input, "term.query"); must(in(input, "desktop"), "鍵盤被要走了");
        gfx = false; fire(win, "peer.down.z-gfx"); must(in(win, "blind"), "z-gfx 不在卻不知道"); gfx = true; settle(1); must(in(win, "using"), "z-gfx 回來要重新登入");
        apps[id].hung = true; fire(desk, "choice.logout"); settle(1); must(in(A(), "unresponsive"), "登出時沒有回答卻不說"); settle(6); must(in(desk, "leaving"), "還有程式卻不等了"); fire(A(), "client.asking"); must(in(A(), "saving"), "登出時慢的程式在問，沒有理它"); fire(A(), "client.kept"); settle(1); must(in(desk, "active"), "登出時說不關了，沒有停"); 
        fire(desk, "choice.logout"); settle(1); fire(A(), "client.kept"); settle(1); must(in(desk, "active"), "慢的程式說不關了，沒有停"); fire(desk, "choice.logout"); fire(desk, "choice.cancel"); settle(1); must(in(A(), "busy") && in(appd, "serving"), "不登出了，程式還在等著結束");
        settle(1); if (!in(W(), "stuck")) settle(1); fire(W(), "kill.chosen"); settle(1); must(apps.empty(), "強制結束沒有用"); 
        id = open1(false); fire(W(), "window.shut"); settle(1); must(apps.empty(), "關了還在");
        // 正在問你同意的時候：鎖定、不同意、登出、程式不在了
        granted.clear(); auto want = [&] { fire(desk, "item.opened"); id = apps.rbegin()->first; settle(1); if (!in(ask, "listening")) settle(1); must(in(ask, "listening"), "沒有問"); };
        want(); fire(win, "key.lock"); settle(1); must(in(ask, "held"), "鎖定了還在問"); key(0); settle(4); must(in(ask, "listening"), "登入後沒有再問"); fire(ask, "answer.no"); settle(1); must(apps.empty() && in(ask, "idle"), "不同意卻沒有收掉");
        want(); fire(ask, "answer.yes"); settle(1); must(!apps.empty() && in(A(), "running"), "同意了卻沒有開"); fire(A(), "window.kill"); settle(1); must(apps.empty(), "收不掉"); granted.clear();
        want(); fire(win, "key.secure"); fire(win, "choice.logout"); settle(3); must(apps.empty() && in(ask, "idle") && in(win, "locked"), "問到一半登出，沒有收乾淨");
        key(0); settle(3); want(); crash(2); settle(1); must(in(ask, "idle"), "要問的不在了還在問"); begin(); settle(3);
        fire(desk, "choice.logout"); crash(2); settle(1); must(!desk, "z-appd 當掉，登出卡住"); begin(); settle(3);
        screen = false; fire(win, "error.screen"); must(in(win, "headless") && in(input, "typing") && in(login, "absent"), "沒有螢幕時鍵盤沒有還回去"); settle(1); screen = true; settle(3); must(in(win, "locked") && in(input, "desktop"), "螢幕回來了卻不能用");
        for (const char* e : {"sources.none", "source.ready", "sources.lost", "source.ready"}) { fire(input, e); if (string(e) != "source.ready") must(in(input, "ready") == false, "鍵盤都沒了卻不知道"); } settle(1); must(in(input, "desktop"), "鍵盤插回來沒有給 z-win");
        crash(0); must(in(input, "typing"), "z-win 當掉，文字的登入不能用"); begin(); settle(3); must(in(input, "desktop") && in(win, "locked"), "z-win 重啟後接不回來");
    }
    for (auto& e : expected) if (!seen.count(e)) printf("  沒走到 %s\n", e.c_str());
    printf("桌面 %d 輪，都對得上；開程式 %ld 次、登出 %ld 次、同意 %ld 件、當掉 %ld 次\n", kRounds, total[0], total[1], total[2], total[3]);
}
