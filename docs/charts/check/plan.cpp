// 提醒、排程、背景工作（A12a、A13）：z-pland、每個提醒或排程一份 z-plan、每件工作一份 z-work，和 z-shell 每一步一份真的 z-errand。助手用一個會答、會不答、會不在的代替。
// 隨機：時間往前、時鐘調過或不能信、設新的、刪掉、暫停、晚點再說、你看到了、z-pland 當掉、z-shell 當掉、資料分區不見、做不成、卡住、取消、漏掉 event。
// 隨時檢查：沒到不響；同一次不響兩則；同一步不會做兩次；同時最多 3 件；暫停、不要了以後不會再做；超出同意的範圍不做。
// 安靜下來後：到期的一則不漏；每件工作都有結果，每一步都有交代。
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

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 9);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen, expected;
std::vector<string> story;
bool calm;
struct Ev { string e; int n = 0; };
struct Box { string name, file; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<Ev> todo; bool fresh = false; int id = 0, tries = 0; };
using P = std::unique_ptr<Box>;
// 提醒和排程：every 0 是只有一次；done 是處理到哪個時間；told 是響過、還沒看到的那一次
struct Plan { int next = 0, every = 0, done = 0, told = 0, kind = 0, work = 0; string at = "waiting"; };     // kind：0 提醒、1 工作、2 工作而且錯過就算了
struct Step { int state = 0, errand = 0, fails = 0; bool judge = false; };                                   // 0 還沒、1 做好、2 卡住、3 跳過、4 沒做
struct Work { std::vector<Step> steps; int cur = -1, plan = 0; bool pause = false, cancel = false; string at = "new"; };
struct Store { std::map<int, Plan> plans; std::map<int, Work> works; int nplan = 0, nwork = 0, nerrand = 0; } now, disk;
struct Job { int work = 0, step = 0, times = 0, result = 0; bool wide = false, ran = false, did = false, over = false; };        // result：1 做好、2 做不成、3 不確定
std::map<int, Job> jobs; P pland; std::map<int, P> plans, works, errands; bool shellup; int gen, high, T;
bool mounted, clockok, ai, slow; long total[6]; std::map<int, int> rung; std::set<std::pair<int, int>> once; std::set<int> gone, reported;

bool in(const P& b, const char* s) { return b && b->c && b->c->is(s); }
string where(const Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
std::vector<Box*> all() { std::vector<Box*> v; if (pland) v.push_back(pland.get()); for (auto* m : {&plans, &works, &errands}) for (auto& [i, p] : *m) if (p) v.push_back(p.get()); return v; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str()); for (size_t i = story.size() > 60 ? story.size() - 60 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : all()) printf("  [%s]%s\n", b->name.c_str(), where(*b).c_str());
    for (auto& [i, p] : now.plans) printf("  計畫 %d：下次 %d 每 %d 處理到 %d 響 %d 種類 %d %s\n", i, p.next, p.every, p.done, p.told, p.kind, p.at.c_str());
    for (auto& [i, w] : now.works) { printf("  工作 %d %s：", i, w.at.c_str()); for (auto& s : w.steps) printf(" %d/%d", s.state, s.errand); printf("\n"); } printf("  時間 %d 分區 %d 時鐘 %d AI %d\n", T, mounted, clockok, ai); exit(1);
}
void post(const P& b, const string& e, int n = 0) { if (b) b->todo.push_back({e, n}); }
void lossy(const P& b, const string& e, int n = 0) { if (calm || rnd(10)) post(b, e, n); }
bool save() { if (!mounted) return false; disk = now; return true; }
bool stored() { return mounted && in(pland, "serving"); }
int active() { int n = 0; for (auto& [i, p] : works) n += in(p, "stepping") || in(p, "doing") || in(p, "judging") || in(p, "checking") || in(p, "stopping") || in(p, "parking"); return n; }
P make(const string& file, int id = 0);
int ownerof(int errand) { for (auto& [i, w] : now.works) if (w.cur >= 0 && w.steps[w.cur].errand == errand) return i; return 0; }
void out(void* x, int, const char* e, const char* t) {
    Box& b = *static_cast<Box*>(x); const string to = t, ev = e;
    if (to == "#_parent") { if (b.file != "z-errand") post(pland, ev, b.id); return; }
    if (to == "#z-assistd") { if (ev == "question.asked") { if (!ai) return lossy(works[b.id], "assistd.none"); lossy(works[b.id], calm || rnd(3) ? "talk.answered" : rnd(2) ? "talk.working" : "talk.failed"); } return; }
    if (to == "#_owner") { if (const int w = ownerof(b.id); w && works.count(w)) lossy(works[w], ev, b.id); return; }
    if (to == "#z-shell") { Work& w = now.works[b.id]; if (!shellup || (!calm && !rnd(10)) || w.cur < 0) return; const int n = w.steps[w.cur].errand;
        if (!errands.count(n)) { if (ev == "work.received") return; Job& j = jobs[n]; j.over |= ev == "work.withdraw"; errands[n] = make("z-errand", n); errands[n]->tries = high; if (n > high) high = n; return; }
        post(errands[n], ev, n); }
}
P make(const string& file, int id) {
    P p = std::make_unique<Box>(); Box& b = *p; b.file = file; b.name = file + (id ? std::to_string(id) : ""); b.id = id;
    string& s = texts[file]; if (s.empty()) { std::ifstream f(dir + "/" + file + ".scxml"); std::stringstream q; q << f.rdbuf(); s = q.str(); }
    constexpr size_t kMem = 64 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8); b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), kMem, 0}; b.c = Chart::create(b.arena);
    Hooks h; h.ctx = &b; h.send = out;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; b.fresh = true; if (b.file == "z-errand" && !strcmp(s, "answered")) { Job& j = jobs[b.id]; if (!j.over && !j.result) j.result = j.did ? 1 : 2; j.over = true; if (j.ran && j.result == 2) once.erase({-j.work, j.step}); } seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); };
    const char* err = nullptr; if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    if (file != "z-errand") for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(file + "." + b.c->state_id(k));
    b.c->start(); return p;
}
bool bad(unsigned n) { return !calm && !rnd(n); }
int after(const Plan& p) { return p.next > p.done ? p.next : p.every ? p.done + p.every - (p.done - p.next) % p.every : 0; }      // 處理到 done 以後的下一次
void act(Box& b) {
    b.fresh = false; auto say = [&](const char* e) { b.todo.push_front({e, 0}); }; auto is = [&](const char* s) { return b.c->is(s); };
    if (b.file == "z-pland") {
        if (is("loading")) { if (!mounted) return say("error.absent"); now = disk; for (auto& [i, p] : now.plans) plans[i] = make("z-plan", i); for (auto& [i, w] : now.works) works[i] = make("z-work", i); say("done"); }
        if (is("saving")) { if (!mounted) return say("error.absent"); Store old = disk; for (auto& [i, p] : old.plans) if (!now.plans.count(i) && !gone.count(i)) { now.plans[i] = p; plans[i] = make("z-plan", i); } for (auto& [i, w] : old.works) if (!now.works.count(i) && !gone.count(-i)) { now.works[i] = w; works[i] = make("z-work", i); }
            now.nplan = std::max(now.nplan, old.nplan); now.nwork = std::max(now.nwork, old.nwork); now.nerrand = std::max(now.nerrand, old.nerrand); save(); say("done"); } return;
    }
    if (b.file == "z-plan") {
        Plan& p = now.plans[b.id]; const int n = after(p);
        if (is("adopt")) say(p.at == "ringing" ? "plan.ringing" : p.at == "paused" ? "plan.paused" : "plan.waiting");
        if (is("aiming")) { p.at = "waiting"; p.told = 0; if (!clockok) return say("error.clock"); say(!n ? "time.none" : n <= T ? "time.passed" : "time.later"); save(); }
        if (is("firing")) { if (!clockok || n > T || !n) die("還沒到就響了"); if (p.kind && !stored()) return say("error.write"); const bool late = T - n > 3; int d = n; if (p.every) while (d + p.every <= T) d += p.every;
            p.done = d; if (!p.kind) { p.at = "ringing"; p.told = d; say("plan.remind"); } else say(p.kind == 2 && late ? "plan.skip" : "plan.work"); if (p.kind) save(); }
        if (is("ringing")) { if (rung[b.id] != p.told) ++total[0]; rung[b.id] = p.told; save(); }
        if (is("paused")) { p.at = "paused"; save(); }
        if (is("ended")) { now.plans.erase(b.id); gone.insert(b.id); save(); } return;
    }
    if (b.file == "z-work") {
        Work& w = now.works[b.id]; auto keep = [&](const char* at) { w.at = at; return save(); };
        if (is("adopt")) say(("work." + w.at).c_str());
        if (is("queued")) { w.cur = -1; keep("between"); int back = 0; for (auto& [i, x] : now.works) back += x.at == "doing" && works.count(i) && in(works[i], "adopt"); if (active() + back < 3 && stored()) say("turn.mine"); }
        if (is("stepping")) { if (active() > 3) die("同時做太多件"); w.cur = -1; if (w.cancel) return say("work.dropped"); if (w.pause) return say("work.held"); bool stuck = false; for (size_t i = 0; i < w.steps.size() && w.cur < 0; ++i) if (!w.steps[i].state) w.cur = int(i); else stuck |= w.steps[i].state == 2;
            if (w.cur < 0) { keep(stuck ? "asking" : "over"); return say(stuck ? "step.blocked" : "step.none"); } if (bad(25)) { w.cur = -1; return say("limit"); } Step& s = w.steps[w.cur]; if (!stored()) { w.cur = -1; return say("error.write"); }
            if (s.judge) { keep("between"); return say("step.judge"); } s.errand = ++now.nerrand; jobs[s.errand] = {b.id, w.cur, gen}; jobs[s.errand].wide = bad(6); keep("doing"); say("step.next"); }
        if (is("checking")) { Step& s = w.steps[w.cur]; if (s.judge) { s.state = b.tries == -2 ? 2 : 1; b.tries = 0; } else { const int r = jobs[s.errand].over ? jobs[s.errand].result : 3; const bool real = b.tries != -3; b.tries = 0;
                if (real && r == 1) s.state = 1; else if (!real || r == 3 || jobs[s.errand].wide || ++s.fails >= 3) s.state = 2; } w.cur = -1; keep("between"); say(s.state == 1 ? "step.done" : s.state ? "step.stuck" : "step.again"); }
        if (is("asking")) keep("asking");
        if (is("parking")) { if (w.cur >= 0) { Step& s = w.steps[w.cur]; if (b.tries != -3 && jobs[s.errand].over && jobs[s.errand].result == 1) s.state = 1; else if (b.tries == -3 || !jobs[s.errand].over || jobs[s.errand].result == 3) s.state = 2; b.tries = 0; } w.cur = -1; w.at = w.cancel ? "over" : "held"; save(); say(w.cancel ? "work.dropped" : "work.held"); }
        if (is("paused")) { w.cur = -1; w.pause = false; if (w.cancel) die("不要了卻變成暫停"); keep("held"); }
        if (is("reporting")) { if (w.cur >= 0 && !w.steps[w.cur].judge && !w.cancel) die("還有一步沒交代"); keep("over"); if (!mounted) return say("error.write"); for (auto& s : w.steps) if (!s.state) { if (!w.cancel) die("漏了一步"); s.state = 4; } reported.insert(b.id); ++total[3]; say("done"); }
        if (is("ended")) { now.works.erase(b.id); gone.insert(-b.id); save(); } return;
    }
    Job& j = jobs[b.id];
    if (is("checking")) { if (j.over) { j.result = j.result ? j.result : 2; return say("error.stopped"); } if (j.times != gen || b.id <= b.tries) { j.result = 3; return say("error.stale"); } if (j.wide) { j.result = 2; return say("error.denied"); } say("errand.granted"); }
    if (is("running")) { if (j.wide) die("超出範圍還是做了"); if (!once.insert({b.id, 0}).second) die("同一個號碼做了兩次"); const Work* w = now.works.count(j.work) ? &now.works[j.work] : nullptr; if (w && w->at == "held") die("暫停了還在做"); if (w && w->at == "over") die("不要了還在做"); if (gone.count(-j.work)) die("結束了還在做");
        if (!once.insert({-j.work, j.step}).second) die("同一步做了兩次"); j.ran = true; ++total[1]; if (!slow && rnd(3)) say(bad(5) ? "error.io" : "done"); }
}
void sweep() {
    for (int n = 0;; ++n) {
        if (n > 6000) die("停不下來"); bool more = false;
        for (Box* b : all()) {
            if (b->fresh) { act(*b); more = true; break; } if (b->todo.empty()) continue;
            Ev e = b->todo.front(); b->todo.pop_front(); more = true; string& s = e.e;
            if (b->file == "z-work") { Work& w = now.works[b->id]; if (s == "errand.result" && (w.cur < 0 || w.steps[w.cur].errand != e.n)) break; if (s == "peer.down.z-shell" && (b->c->is("doing") || b->c->is("stopping"))) b->tries = -3; if (s == "work.pause") w.pause = true; if (s == "work.cancel" && !b->c->is("reporting")) w.cancel = true; if (b->c->is("judging")) { if (s == "limit") b->tries = -2; else if (s == "talk.answered") b->tries = 0; else if (s == "talk.failed" && ++b->tries >= 3) b->todo.push_front({"limit"}); } }
            if (b->file == "z-errand" && b->c->is("running") && s == "done") jobs[b->id].did = true; if (b->file == "z-errand" && b->c->is("stopping") && s == "done") jobs[b->id].did = true;
            const bool wanted = b->file == "z-pland" && s == "work.wanted";
            story.push_back("  " + b->name + " : " + s); b->c->send(s.c_str());
            if (wanted) { bool busy = !stored(); for (auto& [i, w] : now.works) busy |= w.plan == e.n; if (!busy) { const int id = ++now.nwork; Work& w = now.works[id]; w.plan = e.n; w.steps.resize(1 + rnd(4)); for (auto& x : w.steps) x.judge = !slow && !rnd(5); save(); works[id] = make("z-work", id); } post(plans[e.n], busy ? "work.busy" : "work.started"); }
            break;
        }
        for (auto it = plans.begin(); it != plans.end();) if (in(it->second, "ended") && !it->second->fresh) it = plans.erase(it), more = true; else ++it;
        for (auto it = works.begin(); it != works.end();) if (in(it->second, "ended") && !it->second->fresh) { it = works.erase(it); more = true; for (auto& [i, p] : works) if (in(p, "queued")) p->fresh = true; } else ++it;
        for (auto it = errands.begin(); it != errands.end();) if (in(it->second, "end")) it = errands.erase(it), more = true; else ++it;
        if (!more) return;
    }
}
void check() { if (active() > 3) die("同時做太多件"); for (auto& [i, p] : plans) if (in(p, "waiting") && clockok && after(now.plans[i]) <= T && calm) die("到了沒有響"); }
void fire(const P& b, const string& e) { if (!b) return; story.push_back(b->name + " <- " + e); post(b, e); sweep(); }
void later(int n) { T += n; story.push_back("現在 " + std::to_string(T)); if (clockok) { std::vector<int> v; for (auto& [i, p] : plans) v.push_back(i); for (int i : v) if (plans.count(i) && in(plans[i], "waiting") && after(now.plans[i]) <= T) fire(plans[i], "plan.due"); } }
void crash(int k) { ++total[4]; story.push_back(k ? "z-shell 當掉" : "z-pland 當掉"); if (k) { shellup = false; ++gen; high = 0; errands.clear(); for (auto& [i, p] : works) post(p, "peer.down.z-shell"); sweep(); shellup = true; } else { pland.reset(); plans.clear(); works.clear(); now = {}; for (auto& [i, p] : errands) post(p, "owner.gone"); sweep(); } }
void begin() { if (!pland) { pland = make("z-pland"); sweep(); } }
bool add(int kind) { if (!stored()) return false; const int id = ++now.nplan; Plan& p = now.plans[id]; p.next = T + 1 + int(rnd(9)); p.every = rnd(2) ? 5 + int(rnd(9)) : 0; p.kind = kind; save(); plans[id] = make("z-plan", id); sweep(); return true; }
void direct() { if (!stored()) return; const int id = ++now.nwork; Work& w = now.works[id]; w.steps.resize(1 + rnd(5)); for (auto& x : w.steps) x.judge = !rnd(6); save(); works[id] = make("z-work", id); sweep(); }
void tick(Box* b) {
    auto is = [&](const char* s) { return b->c->is(s); }; if (b->file == "z-pland" && !is("unsaved")) return; if (b->file == "z-plan" && !is("unsure")) return;
    if (b->file == "z-work") { if (is("queued")) { b->fresh = true; sweep(); return; } if (!is("doing") && !is("judging") && !is("stopping") && !is("reporting")) return; }
    if (b->file == "z-errand") { if (is("running")) return fire(errands[b->id], "done"); if (is("stopping")) return fire(errands[b->id], rnd(2) ? "job.stopped" : "done"); return; }
    b->todo.push_back({"timeout"}); sweep();
}
int main(int, char** argv) {
    dir = argv[1]; const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 10000;
    auto pick = [](std::map<int, P>& m) -> P* { return m.empty() ? nullptr : &std::next(m.begin(), rnd(m.size()))->second; };
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); pland.reset(); plans.clear(); works.clear(); errands.clear(); jobs.clear(); now = disk = {}; rung.clear(); once.clear(); gone.clear(); reported.clear(); calm = false; mounted = rnd(8); clockok = ai = shellup = true; gen = 1; high = 0; T = 10; begin();
        for (int n = 0, k = rnd(300); n < k; ++n) { switch (rnd(18)) {
            case 0: case 1: later(1 + rnd(4)); break; case 2: if (plans.size() < 5) add(rnd(3)); break; case 3: if (works.size() < 6) direct(); break;
            case 4: if (P* p = pick(plans); p && in(*p, "ringing")) { if (rnd(4)) fire(*p, "plan.seen"); else { Plan& q = now.plans[(*p)->id]; if (!q.every) q.next = T + 3; fire(*p, "plan.snoozed"); } } break;
            case 5: if (P* p = pick(plans); p && !rnd(3)) { const int i = (*p)->id; if (in(*p, "waiting") && rnd(2)) fire(*p, "plan.held"); else if (in(*p, "paused")) { now.plans[i].done = T; if (now.plans[i].next <= T && !now.plans[i].every) now.plans[i].next = T + 2; fire(*p, "plan.resumed"); } else if (!rnd(3)) fire(*p, "plan.removed"); else if (in(*p, "waiting") || in(*p, "ringing")) { now.plans[i].next = T + 2; now.plans[i].done = T; fire(*p, "plan.changed"); } } break;
            case 6: if (!rnd(4)) { mounted = !mounted; if (!mounted && in(pland, "serving")) fire(pland, "error.write"); } break; case 7: if (!rnd(3)) { clockok = !clockok; if (clockok) for (auto& [i, p] : plans) post(p, "clock.changed"); sweep(); } break;
            case 8: if (!rnd(4)) crash(rnd(2)); break; case 9: begin(); break; case 10: ai = rnd(4); break;
            case 11: if (P* p = pick(works); p && !in(*p, "reporting")) fire(*p, "work.pause"); break; case 12: if (P* p = pick(works); p && in(*p, "paused")) fire(*p, "work.resume"); break; case 13: if (P* p = pick(works); p && !rnd(4)) fire(*p, "work.cancel"); break;
            case 14: if (P* p = pick(works); p && in(*p, "asking")) { const bool go = rnd(2); for (auto& s : now.works[(*p)->id].steps) if (s.state == 2) { s.state = go && !s.errand ? 0 : 3; s.fails = 0; } fire(*p, go ? "answer.go" : "answer.skip"); } break;
            default: { auto v = all(); if (!v.empty()) tick(v[rnd(v.size())]); } } check(); }
        // 安靜下來
        calm = mounted = ai = true; begin(); auto settle = [&](int n) { while (n--) { std::vector<string> v; for (Box* b : all()) v.push_back(b->name); for (auto& s : v) for (Box* b : all()) if (b->name == s) { tick(b); break; } } }; auto must = [&](bool ok, const char* why) { if (!ok) die(why); };
        settle(3); must(in(pland, "serving"), "z-pland 沒有好"); clockok = true; settle(2); later(0); check();
        for (int k = 0; k < 60 && !works.empty(); ++k) { std::vector<int> v; for (auto& [i, p] : works) v.push_back(i); for (int i : v) { if (!works.count(i)) continue; if (in(works[i], "paused")) fire(works[i], "work.resume"); else if (in(works[i], "asking")) { for (auto& s : now.works[i].steps) if (s.state == 2) s.state = 3; fire(works[i], "answer.skip"); } } settle(1); } must(works.empty(), "有一件工作卡著");
        for (auto& [i, p] : plans) must(in(p, "waiting") || in(p, "ringing") || in(p, "paused"), "有一個提醒卡著");
        { std::vector<int> v; for (auto& [i, p] : plans) v.push_back(i); for (int i : v) fire(plans[i], "plan.removed"); } must(plans.empty() && now.plans.empty(), "刪不掉");
        // 照順序做一遍：響、晚點再說、當掉後一則、關機錯過、排程不疊、存不了
        auto fresh = [&](int kind, int every) { const int id = ++now.nplan; Plan& p = now.plans[id]; p.next = T + 5; p.every = every; p.kind = kind; save(); plans[id] = make("z-plan", id); sweep(); return id; };
        int a = fresh(0, 0); later(4); must(in(plans[a], "waiting"), "太早響"); later(1); must(in(plans[a], "ringing"), "沒有響"); const long r0 = total[0]; crash(0); begin(); must(in(plans[a], "ringing") && total[0] == r0, "當掉後變成兩則，或不見了"); now.plans[a].next = T + 3; fire(plans[a], "plan.snoozed"); must(in(plans[a], "waiting"), "晚點再說沒有用"); crash(0); later(9); begin(); must(in(plans[a], "ringing"), "關機錯過的沒有說"); fire(plans[a], "plan.seen"); must(!plans.count(a), "看過了還在");
        a = fresh(0, 7); later(30); must(in(plans[a], "ringing"), "重複的沒有響"); { const long r = total[0]; fire(plans[a], "plan.seen"); must(in(plans[a], "waiting") && total[0] == r, "錯過的沒有合成一次"); } clockok = false; fire(plans[a], "clock.changed"); must(in(plans[a], "unsure"), "時鐘不能信卻不說"); T += 20; clockok = true; fire(plans[a], "clock.changed"); must(in(plans[a], "ringing"), "時鐘好了沒有補說"); mounted = false; fire(pland, "error.write"); fire(plans[a], "plan.seen"); later(8); must(in(plans[a], "ringing"), "存不了，提醒就不響了"); mounted = true; settle(2); must(in(pland, "serving"), "存得了卻沒有接回來"); fire(plans[a], "plan.removed");
        slow = true; a = fresh(1, 6); later(5); must(works.size() == 1, "排程的工作沒有開始"); const int w = works.begin()->first; fire(works[w], "work.pause"); settle(2); if (works.count(w)) { must(in(works[w], "paused"), "停不下來"); later(7); must(works.size() == 1, "上一次還沒做完又開一份"); crash(0); begin(); must(in(works[w], "paused"), "重開後自己又做了"); slow = false; fire(works[w], "work.resume"); settle(12); must(!works.count(w), "繼續以後沒有做完"); must(reported.count(w), "做完沒有報告"); } slow = false; settle(9); fire(plans[a], "plan.removed"); settle(9);
        a = fresh(2, 0); crash(0); later(40); begin(); must(works.empty() && !plans.count(a), "說好錯過就算了，還是做了");
        for (int i = 0; i < 5; ++i) direct(); settle(1); check(); settle(30); must(works.empty(), "五件沒有都做完");
        ai = false; { const int id = ++now.nwork; now.works[id].steps.resize(2); now.works[id].steps[0].judge = true; save(); works[id] = make("z-work", id); sweep(); settle(4); must(in(works[id], "judging"), "助手關著，沒有在那一步等"); ai = true; settle(6); must(!works.count(id), "助手回來了沒有接著做"); }
        if (!now.works.empty() || !disk.works.empty()) die("有工作沒收乾淨");
    }
    for (auto& e : expected) if (!seen.count(e)) printf("  沒走到 %s\n", e.c_str());
    printf("提醒和背景工作 %d 輪，都對得上；響 %ld 次、做 %ld 步、報告 %ld 件、當掉 %ld 次\n", kRounds, total[0], total[1], total[3], total[4]);
}
