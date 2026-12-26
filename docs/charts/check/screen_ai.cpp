// P3 的流程放在一起跑：z-init（z-service 每支一份、z-screen、z-fix）、z-gfx、z-taiji、z-yang、z-yin（都跑 z-agent）、一支普通服務。
// 隨機當掉（每一支服務、z-init 換人接手）、時間到、動作失敗、GDB 停住、z-gfx 卡住。通道一對一條、先進先出，不同條之間先後隨機，偶爾會掉。
// 每一步都檢查：不會兩邊同時在畫；換上的圖沒有試滿 30 秒，就不會被當成「留著用」（z-init 在試用中換人也一樣）。安靜下來後檢查：z-gfx 在就由它畫，不在就由 z-init 畫；有 AI 活著就剛好一支值班；提案做完。
// 第二個參數：1 = 重建服務時不清通道（對照用，要失敗）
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

enum { Gfx, Taiji, Yang, Yin, Demo, Count };
const char* const kNames[Count] = {"z-gfx", "z-taiji", "z-yang", "z-yin", "z-demo"};
struct Box { string file; int id = -1; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> names; };
struct Msg { string ev; int about; };
std::mt19937 rng(5);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
bool dirty = false, calm = false, headless = false;
std::map<string, string> texts;
Box life[Count], screen, fix, app[Count], splash; // splash：開機畫面，z-gfx 跑的
bool began = false;                    // 有開始播動畫
int boot = 0, gfx_gen = 0;             // 開機：0 還在開、1 好了、2 出錯；z-gfx 第幾次啟動
bool smooth = false;                   // 這一輪 z-gfx 不當掉、z-init 不換人：開機畫面要能順利走完
bool normal = true;                    // 開機選項
bool alive[Count];                      // 有自己的記憶體、可能在執行
int faults[Count];
bool lent = false;                      // 服務表裡記的：畫面借出去了
int trial = -1, asker = -1, about = -1; // z-fix 正在試哪一支、誰提的；目前這個 event 講的是哪支服務
bool builtin[Count], tried[Count];
enum Step { None, Switching, Trying, Undoing } fixing = None; // 服務表裡記的：提案做到哪一步。z-init 換人也還在
bool half = false;                      // 記了「做到哪一步」，還沒動手 z-init 就當掉
bool owed = false;                      // 試用中當掉了，還沒退回
bool passed[Count];                     // 換上的圖試滿 30 秒了
bool ran[Count];                        // 現在這一代是用新的圖建的
int prefer = Yang;                      // z-taiji 記得現在用哪一支
int backlog[Count];                     // 值班時記下來還沒看的
std::deque<Msg> ring[Count + 1][Count + 1]; // [誰送的][誰收]；Count = z-init
std::deque<std::pair<Box*, Msg>> inner;     // z-init 裡面，圖和圖之間
std::vector<string> story;
std::set<string> seen;

[[noreturn]] void die(const char* why) {
    printf("%s\n", why);
    for (size_t i = story.size() > 60 ? story.size() - 60 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    std::vector<Box*> all{&screen, &fix, &splash};
    for (int i = 0; i < Count; ++i) { all.push_back(&life[i]); all.push_back(&app[i]); }
    for (Box* b : all) if (b->c) { printf("  [%s %s]", b->file.c_str(), b->id >= 0 ? kNames[b->id] : ""); for (int k = 1; k < b->c->state_count(); ++k) if (b->c->state_id(k) && b->c->is(b->c->state_id(k))) printf(" %s", b->c->state_id(k)); printf("\n"); }
    exit(1);
}
bool in(const Box& b, const char* s) { return b.c && b.c->is(s); }
void check_drawing() { if (alive[Gfx] && in(app[Gfx], "showing") && in(screen, "own")) die("兩邊同時在畫"); }
int who(const string& n) { for (int i = 0; i < Count; ++i) if (n == kNames[i]) return i; return -1; }

void fire(Box& b, const string& ev, int ab);
bool calm_or_kept() { return calm || rnd(25); } // 通道滿了會丟：混亂的時候 25 個丟 1 個
void on_send(void* x, int, const char* ev, const char* to) {
    Box& b = *static_cast<Box*>(x);
    const string t = to;
    const bool in_init = &b == &screen || &b == &fix || (b.id >= 0 && &b == &life[b.id]);
    const int from = in_init ? Count : b.id;
    if (t == "#_splash") { fire(splash, ev, -1); return; }
    if (t == "#z-debugd") return; // 除錯流程另外有 debug.cpp
    if (t == "#_fix") { if (trial == b.id && in(fix, "trial")) owed = true; if (trial == b.id) inner.push_back({&fix, {ev, b.id}}); return; }
    if (t == "#_service") { const int id = &b == &screen ? int(Gfx) : trial; if (id >= 0) inner.push_back({&life[id], {ev, id}}); return; }
    if (t == "#_asker") { const int a = string(ev) == "fix.rejected" && in(fix, "trial") ? about : asker; if (a >= 0 && calm_or_kept()) ring[Count][a].push_back({ev, -1}); return; }
    if (t == "#z-init") { if (calm_or_kept()) ring[from][Count].push_back({ev, b.id}); return; }
    const int id = who(t.substr(1));
    if (id < 0) die(("不認得 " + t).c_str());
    if (calm_or_kept()) ring[from][id].push_back({ev, in_init ? b.id : about});
}
void load(Box& b);
void settle(Box& b);
void load(Box& b) {
    string& s = texts[b.file];
    if (s.empty()) { std::ifstream f(dir + "/next/" + b.file + ".scxml"); if (!f) f.open(dir + "/" + b.file + ".scxml"); std::stringstream q; q << f.rdbuf(); s = q.str(); }
    if (!b.mem) b.mem.reset(new uint64_t[1 << 13]);
    std::fill(b.mem.get(), b.mem.get() + (1 << 13), 0);
    b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), size_t(8) << 13, 0};
    b.c = Chart::create(b.arena);
    b.names.clear();
    Hooks h;
    h.ctx = &b;
    h.send = on_send;
    h.on_enter = [](void* p, int, const char* s) {
        Box& b = *static_cast<Box*>(p);
        seen.insert(b.file + "." + s);
        const string st = s;
        if (&b == &screen) { if (st == "own") lent = false; if (st == "lent") lent = true; }
        if (&b == &fix) { 
            if (st == "applying") { fixing = Switching; passed[trial] = false; half = !calm && !rnd(5); if (!half) builtin[trial] = true; }
            if (st == "trial") fixing = Trying;
            if (st == "reverting") { fixing = Undoing; half = !calm && !rnd(5); if (!half) { owed = false; builtin[trial] = false; tried[trial] = true; } }
            if (st == "idle") { fixing = None; if (owed) die("試用中當掉，卻留著用"); if (trial >= 0 && builtin[trial] && !passed[trial]) die("新的圖沒有試滿就留著用"); }
        }
        if (b.id == Yang || b.id == Yin) if (st == "diagnosing" && backlog[b.id]) --backlog[b.id];
        check_drawing();
    };
    h.on_invoke = [](void*, int, const char*, const char*, const char*) { splash.id = Gfx; splash.file = "z-splash"; load(splash); splash.c->start(); settle(splash); };
    h.on_cancel = [](void*, int, const char*) { splash.c = nullptr; };
    const char* err = nullptr;
    if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) printf("%s 讀不懂：%s\n", b.file.c_str(), err), exit(1);
}
void settle(Box& b);
void fire(Box& b, const string& ev, int ab) {
    if (!b.c || !b.c->running()) return;
    const int old = about;
    about = ab;
    if ((b.id == Yang || b.id == Yin) && &b == &app[b.id] && ev == "service.fault" && in(b, "proposing")) ++backlog[b.id];
    if (&b == &app[Taiji] && ev == "swap") prefer = Yang + Yin - prefer;
    b.names.push_back(ev);
    if (b.names.size() > 64) b.names.pop_front();
    b.c->send(b.names.back().c_str());
    if (&b == &screen && ev == "splash.query" && boot) inner.push_back({&screen, {boot == 1 ? "boot.done" : "boot.failed", -1}});
    settle(b);
    about = old;
}
void peers(int id, bool up) { // 每支服務的框架看到對方在不在；z-init 自己的圖也收得到
    const string ev = string(up ? "peer.up." : "peer.down.") + kNames[id];
    if (!up && !dirty) { ring[id][Count].clear(); ring[Count][id].clear(); } // 先清它和 z-init 之間的兩條，再告訴別人
    if (id == Gfx) inner.push_back({&screen, {ev, id}});
    if ((id == Yang || id == Yin) && alive[Taiji]) fire(app[Taiji], ev, -1);
}
void kill(int id) { if (!alive[id]) return; alive[id] = false; app[id].c = nullptr; if (id == Gfx) splash.c = nullptr; backlog[id] = 0; peers(id, false); }
void build(int id) {
    app[id].id = id;
    app[id].file = id == Yang || id == Yin ? "z-agent" : id == Demo ? "" : kNames[id];
    alive[id] = true; ran[id] = builtin[id];
    if (id == Taiji) prefer = Yang;
    if (id == Gfx) ++gfx_gen;
    if (id != Demo) { load(app[id]); app[id].c->start(); settle(app[id]); }
}
bool bad(unsigned n) { return !calm && !rnd(n); }
const char* result(Box& b) {
    if (b.id >= 0 && &b == &life[b.id]) {
        const int id = b.id;
        if (in(b, "waiting")) return "deps.ready";
        if (in(b, "stopping")) { kill(id); return ++faults[id] > 3 && !calm ? (faults[id] = 0, "limit") : "done"; }
        if (in(b, "quarantined")) { kill(id); return "backup.ready"; }
        return nullptr;
    }
    if (&b == &screen) return in(b, "adopt") ? (headless ? "error.absent" : lent && alive[Gfx] ? "screen.busy" : "screen.free") : nullptr;
    if (&b == &fix) {
        if (in(b, "checking")) { const bool ok = trial >= 0 && alive[trial] && !builtin[trial] && !tried[trial]; return ok ? "done" : "error.same"; }
        if (in(b, "adopt")) return fixing == Switching ? "fix.switching" : fixing == Trying ? (alive[trial] && !ran[trial] ? "fix.switching" : "fix.trying") // 還沒真的換過去，就重做一次
            : fixing == Undoing ? "fix.undoing" : "fix.none";
        return (in(b, "applying") || in(b, "reverting")) && !half ? "done" : nullptr;
    }
    if (&b == &splash) return in(b, "choosing") ? (normal && !boot && gfx_gen == 1 && !began ? (began = true, "mode.normal") : "mode.messages") : in(b, "fading") ? "done" : nullptr;
    if (b.id == Gfx && in(b, "showing") && !smooth && bad(60)) return "error.map";
    if (b.id == Taiji && in(b, "choosing")) { if (!alive[prefer]) prefer = Yang + Yin - prefer; return !alive[prefer] ? (prefer = Yang, "pick.none") : prefer == Yang ? "pick.yang" : "pick.yin"; }
    if (b.id == Yang || b.id == Yin) {
        if (in(b, "diagnosing")) return rnd(3) ? "agent.ready" : "agent.unknown";
        if (in(b, "monitoring") && backlog[b.id]) return "fault.pending";
    }
    return nullptr;
}
void settle(Box& b) { for (int n = 0; b.c; ++n) { if (n > 50) die("動作的結果停不下來"); const char* r = result(b); if (!r) break; b.c->send(r); } }
void run_inner() { for (int n = 0; !inner.empty(); ++n) { if (n > 500) die("z-init 裡面停不下來"); auto [b, m] = inner.front(); inner.pop_front(); fire(*b, m.ev, m.about); } }
void deliver(int from, int to) {
    auto& q = ring[from][to];
    if (q.empty() || (to < Count && !alive[to])) return;
    const Msg m = q.front();
    q.pop_front();
    if (to < Count) { if (to != Demo) fire(app[to], m.ev, m.about); }
    else if (m.ev == "agent.propose") { if (in(fix, "idle")) { trial = Demo; asker = m.about; } fire(fix, m.ev, m.about); }
    else fire(screen, m.ev, m.about);
    run_inner();
}
bool any() { for (int a = 0; a <= Count; ++a) for (int b = 0; b <= Count; ++b) if (!ring[a][b].empty() && (b == Count || alive[b])) return true; return false; }
void flush() { for (int n = 0; any(); ++n) { if (n > 20000) die("程式之間停不下來"); deliver(rnd(Count + 1), rnd(Count + 1)); } }
void ready(int id) { if (!in(life[id], "starting")) return; build(id); fire(life[id], "ready", -1); peers(id, true); run_inner(); }
void start_init(bool takeover) {
    inner.clear();
    for (int i = 0; i < Count; ++i) {
        const bool was_up = in(life[i], "running") || in(life[i], "held"), gave = in(life[i], "gave_up");
        const bool lost = in(life[i], "held") || in(life[i], "inspecting");
        life[i].id = i; life[i].file = "z-service"; load(life[i]); life[i].c->start(); settle(life[i]);
        fire(life[i], !takeover ? "table.new" : gave ? "table.gave_up" : was_up && !lost ? "table.running" : "table.suspect", -1);
    }
    if (fixing == None) trial = -1;
    fix.file = "z-fix"; load(fix); fix.c->start(); settle(fix);
    screen.file = "z-screen"; load(screen); screen.c->start(); settle(screen);
    run_inner();
}
void timers(Box& b, const char* st) { if (in(b, st)) { fire(b, "timeout", -1); run_inner(); } }
void step() {
    if (in(fix, "applying") || in(fix, "reverting")) { story.push_back("提案做到一半，z-init 換人接手"); start_init(true); return; }
    const int id = in(fix, "trial") && rnd(2) ? int(Demo) : int(rnd(Count));
    const string n = string(" ") + kNames[id];
    if (!boot && (!smooth || began) && !rnd(smooth ? 40 : 150)) { boot = 1 + rnd(2); story.push_back(boot == 1 ? "系統開好了" : "開機出錯"); if (in(screen, "lent")) { fire(screen, boot == 1 ? "boot.done" : "boot.failed", -1); run_inner(); } }
    if (splash.c && !rnd(30)) { static const char* const e[] = {"timeout", "timeout", "movie.end", "key.pressed", "error.movie"}; fire(splash, e[rnd(5)], -1); }
    const unsigned what = rnd(14);
    if (smooth && ((what == 6 && id == Gfx) || what == 8 || what == 9 || what == 13)) return;
    switch (what) {
    case 0: case 1: case 2: case 3: deliver(rnd(Count + 1), rnd(Count + 1)); break;
    case 4: case 5: ready(id); break;
    case 6: if (in(life[id], "running")) { story.push_back("當掉" + n); fire(life[id], "fault", -1); run_inner(); } break;
    case 7: if (in(life[id], "inspecting")) { fire(life[id], rnd(2) ? "target.done" : "timeout", -1); run_inner(); } break;
    case 8: if (in(life[id], "running") && !rnd(3)) { story.push_back("GDB 停住" + n); fire(life[id], "target.hold", -1); } else if (in(life[id], "held")) { fire(life[id], rnd(4) ? "target.resume" : "target.gone", -1); run_inner(); } break;
    case 9: if (in(screen, "lent") && in(life[Gfx], "running") && !rnd(3)) { story.push_back("z-gfx 卡住"); fire(screen, "screen.stalled", -1); run_inner(); } break;
    case 10: if (alive[Gfx]) timers(app[Gfx], "claiming"); break;
    case 11: if (in(fix, "trial") && !rnd(12)) { story.push_back("試用滿 30 秒"); if (alive[trial] && !ran[trial]) die("試的不是新的圖"); passed[trial] = true; timers(fix, "trial"); } if (rnd(4)) break; for (int w : {Yang, Yin}) if (alive[w]) timers(app[w], "proposing"); break;
    case 12: if (alive[Taiji] && !rnd(30)) { story.push_back("互換"); fire(app[Taiji], "swap", -1); } break;
    default:
        if (!rnd(5)) { story.push_back("z-init 換人接手"); start_init(true); }
        else if (!rnd(3) && in(life[id], "gave_up")) { fire(life[id], "cmd.restart", -1); run_inner(); }
        else if (!rnd(6) && in(life[id], "starting")) { fire(life[id], "timeout", -1); run_inner(); }
    }
    check_drawing();
}
int main(int argc, char** argv) {
    dir = argv[1];
    dirty = argc > 2;
    constexpr int kRounds = 6000; int shown[2] = {};
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); fixing = None; owed = false; calm = false; lent = false; trial = asker = -1; headless = !rnd(10); boot = gfx_gen = 0; began = false; normal = rnd(5); smooth = rnd(3) == 0; splash.c = nullptr;
        for (auto& a : ring) for (auto& q : a) q.clear();
        for (int i = 0; i < Count; ++i) { alive[i] = false; app[i].c = nullptr; life[i].c = nullptr; faults[i] = backlog[i] = 0; passed[i] = builtin[i] = tried[i] = false; }
        start_init(false);
        for (int i = 0, n = rnd(1200); i < n; ++i) step();
        calm = true; if (!boot) boot = 1 + rnd(2);
        if (in(fix, "applying") || in(fix, "reverting")) start_init(true);
        for (int k = 0; k < 10; ++k) {
            for (int i = 0; i < Count; ++i) {
                if (in(life[i], "inspecting")) { fire(life[i], "timeout", -1); run_inner(); }
                if (in(life[i], "held")) { fire(life[i], "target.resume", -1); run_inner(); }
                ready(i);
            }
            flush();
            if (alive[Gfx]) timers(app[Gfx], "claiming");
            timers(splash, "playing"); timers(splash, "holding");
            if (in(screen, "lent") && alive[Gfx] && in(app[Gfx], "headless")) { fire(screen, "screen.stalled", -1); run_inner(); }
            if (alive[Taiji]) { timers(app[Taiji], "yang_monitors"); timers(app[Taiji], "yin_monitors"); }
            if (in(fix, "trial")) passed[trial] = true;
            timers(fix, "trial");
            for (int w : {Yang, Yin}) if (alive[w]) timers(app[w], "proposing");
            flush();
        }
        const bool showing = alive[Gfx] && in(app[Gfx], "showing");
        if (headless ? !in(screen, "none") || showing : showing ? !in(screen, "lent") : !in(screen, "own")) die("畫面沒有人畫，或對不上");
        if (showing != !!splash.c) die("開機畫面該在卻不在，或該收卻沒收");
        if (showing) { ++shown[in(splash, "finished")]; if (gfx_gen == 1 && normal && boot == 1 && began && !in(splash, "finished")) die("順利開好，卻沒有走完動畫"); if (!in(splash, "messages") && !(boot == 1 && in(splash, "finished"))) die(boot == 2 ? "開機出錯，卻沒有切到訊息模式" : "開好了，動畫還在"); }
        if (alive[Gfx] && !showing && !in(app[Gfx], "headless")) die("z-gfx 沒有要到畫面");
        if (alive[Taiji]) {
            int on = 0, left = 0;
            for (int w : {Yang, Yin}) if (alive[w]) { ++left; on += in(app[w], "monitoring"); }
            if (on != (left ? 1 : 0)) die("值班的 AI 不是剛好一支");
        }
        if (!in(fix, "idle")) die("提案沒有做完");
        if (alive[Demo] && ran[Demo] != builtin[Demo]) die("跑的圖和服務表記的不一樣");
    }
    printf("畫面和 AI 流程 %d 輪，都對得上；走過 %zu 個 state；開機畫面：順利開完 %d 輪、訊息模式 %d 輪\n", kRounds, seen.size(), shown[1], shown[0]);
    for (const char* f : {"z-gfx", "z-splash", "z-screen", "z-taiji", "z-agent", "z-fix"}) { Box b; b.file = f; load(b); for (int k = 1; k < b.c->state_count(); ++k) if (!seen.count(string(f) + "." + b.c->state_id(k))) printf("  沒走到 %s.%s\n", f, b.c->state_id(k)); }
}
