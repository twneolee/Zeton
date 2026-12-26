// 桌面上問助手（A11b）：z-assistd、每個對話一份 z-talk，z-shell 每件事一份 z-errand，z-taiji 每件一份 z-review，z-win 的 z-ask，桌面的 z-prompt、z-report，兩個 chat。
// 隨機：問、改問、取消、關視窗、開成對話、AI 開關、模型不在、助手卡住、每一支當掉、鎖定、太極說不行、你不同意、內容中間變了、通知、漏掉 event。
// 隨時檢查：會改東西的，太極沒說可以、你沒同意那一份就不會做；同一件不會做兩次；不急的通知不打斷；鎖著的時候不報告。
// 安靜下來後：每個視窗都問得到答案，助手關掉、卡住時桌面照樣有結果，緊急的通知一定顯示，叫停的就不會再做。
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

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 7);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen, expected;
std::vector<string> story;
bool calm;
struct Ev { string e; int n = 0, m = 0; };
struct Box { string name, file; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<Ev> todo; bool fresh = false; int id = 0, tries = 0; };
using P = std::unique_ptr<Box>;
P assistd, shell, taiji, prompt, report, ask, chat[4];                     // chat[2]、chat[3]；1 是桌面
std::map<int, P> talks, errands, reviews;
struct Talk { int asked = 0, q = 0, next = 0, answer = 0, pending = 0, steps = 0; bool over = false, cancelled = false; };   // asked：視窗問到第幾題；其他是 z-talk 記的，存在磁碟上
std::map<int, Talk> book;
struct Job { int times = 0, content = 1, request = 0, reviewed = 0, consent = 0; bool change = false, ran = false, over = false; };
std::map<int, Job> jobs;
struct Note { bool urgent, told = false, done = false; };
std::vector<Note> notes; int note;                                          // 通知；正在報告哪一則
int talkof[4], nexttalk, nextjob, nextreq, gen, high; bool ai, model, hung, visible, busyuser, honest, slow, plain;   // plain：太極和你都說好
std::map<int, bool> answers; std::deque<int> askq; int askreq, askshown; long total[8]; int fell, dropped;      // 桌面改用自己找幾次、chat 說助手不能用幾次

bool in(const P& b, const char* s) { return b && b->c && b->c->is(s); }
string where(const Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
bool helper(const Box& b) { return b.file == "z-assistd" || b.file == "z-talk"; }
std::vector<Box*> all() { std::vector<Box*> v; for (P* p : {&assistd, &shell, &taiji, &prompt, &report, &ask, &chat[2], &chat[3]}) if (*p) v.push_back(p->get()); for (auto* m : {&talks, &errands, &reviews}) for (auto& [i, p] : *m) if (p) v.push_back(p.get()); return v; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str()); for (size_t i = story.size() > 70 ? story.size() - 70 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : all()) printf("  [%s]%s\n", b->name.c_str(), where(*b).c_str()); for (auto& [i, t] : book) printf("  對話 %d：問到 %d 在做 %d 接著 %d 有答案 %d 等 %d\n", i, t.asked, t.q, t.next, t.answer, t.pending);
    printf("  AI %d 模型 %d 卡 %d 看得到 %d\n", ai, model, hung, visible); exit(1);
}
void post(const P& b, const string& e, int n = 0, int m = 0) { if (b) b->todo.push_back({e, n, m}); }
void lossy(const P& b, const string& e, int n = 0, int m = 0) { if (calm || rnd(10)) post(b, e, n, m); }
P make(const string& file, int id = 0);
int window(int talk) { for (int w = 1; w < 4; ++w) if (talkof[w] == talk) return w; return 0; }
P& pane(int w) { return w == 1 ? prompt : chat[w]; }
Job* jobof(int request) { for (auto& [n, j] : jobs) if (j.request == request && errands.count(n)) return &j; return nullptr; }
void out(void* x, int, const char* e, const char* t) {
    Box& b = *static_cast<Box*>(x); const string to = t, ev = e;
    if (to == "#z-assistd" || to == "#_owner") {
        if (b.file == "z-report") return lossy(assistd, ev, note);
        if (b.file == "z-errand") { for (auto& [i, p] : talks) if (book[i].pending == b.id) return lossy(p, ev, b.id); return; }
        const int w = b.file == "chat" ? b.id : 1; return lossy(assistd, ev, talkof[w], book[talkof[w]].asked);
    }
    if (to == "#_window") { if (b.file == "z-talk") return lossy(pane(window(b.id)), ev, book[b.id].q); for (int w = 1; w < 4; ++w) lossy(pane(w), ev, -1); return; }
    if (to == "#z-shell") { if (b.file == "z-review") { if (errands.count(b.id)) lossy(errands[b.id], ev, b.id, b.tries); return; } return lossy(shell, ev, book[b.id].pending); }
    if (to == "#z-taiji") return lossy(taiji, ev, b.id, jobs[b.id].content);
    if (to == "#z-win") { if (b.file != "z-errand") return; const int r = jobs[b.id].request; if (ev == "errand.withdraw") { std::erase(askq, r); if (askreq == r) post(ask, ev); return; } if (calm || rnd(10)) { bool dup = askreq == r; for (int q : askq) dup |= q == r; if (ask && !dup) { askq.push_back(r); ask->fresh |= in(ask, "idle"); } } return; }
    if (to == "#_requester") { for (auto& [i, p] : errands) if (jobs[i].request == b.id) lossy(p, ev, b.id, askshown); return; }
    if (to == "#_prompt") return post(prompt, ev, 1);
    if (to == "#z-desk") return lossy(report, ev, note);
    if (to == "#_parent") { if (b.file == "z-talk") post(assistd, ev, b.id); if (b.file == "z-errand") post(shell, ev, b.id); if (b.file == "z-review") post(taiji, ev, b.id);
        if (ev == "prompt.chat") for (int w : {2, 3}) if (!chat[w]) { talkof[w] = talkof[1]; talkof[1] = ++nexttalk; chat[w] = make("chat", w); break; } }
}
P make(const string& file, int id) {
    P p = std::make_unique<Box>(); Box& b = *p; b.file = file; b.name = file + (id ? std::to_string(id) : ""); b.id = id;
    string& s = texts[file]; if (s.empty()) { std::ifstream f(dir + "/next/" + file + ".scxml"); if (!f) f.open(dir + "/" + file + ".scxml"); std::stringstream q; q << f.rdbuf(); s = q.str(); }
    constexpr size_t kMem = 64 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8); b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), kMem, 0}; b.c = Chart::create(b.arena);
    Hooks h; h.ctx = &b; h.send = out;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; b.fresh = true; if (!strcmp(s, "falling")) ++fell; if (!strcmp(s, "offline")) ++dropped; seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); if (b.file == "z-talk" && !strcmp(s, "doing") && !book[b.id].pending) { const int n = book[b.id].pending = ++nextjob; jobs[n].times = gen; jobs[n].change = rnd(2) || plain; } if (b.file == "z-errand" && !strcmp(s, "asking") && !jobs[b.id].request) jobs[b.id].request = ++nextreq; };
    const char* err = nullptr; if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    if (file != "z-ask" && file != "z-shell" && file != "z-taiji") for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(file + "." + b.c->state_id(k));
    b.c->start(); return p;
}
bool bad(unsigned n) { return !calm && !rnd(n); }
void act(Box& b) {
    b.fresh = false; auto say = [&](const char* e) { b.todo.push_front({e, -2}); }; auto is = [&](const char* s) { return b.c->is(s); };
    if (b.file == "z-assistd") { if (is("loading")) say(!ai ? "ai.off" : bad(8) ? "error.absent" : "done"); if (is("serving") && !ai) say("ai.off"); if (is("closing")) { if (talks.empty()) say("talks.none"); for (auto& [i, p] : talks) post(p, "ai.off"); } if (is("off")) { talks.clear(); if (ai) say("ai.on"); } return; }
    if (b.file == "z-talk") {
        Talk& t = book[b.id]; if (is("loading")) { if (bad(9)) t = Talk{t.asked}; say(t.pending ? "errand.pending" : "done"); t.over = t.cancelled = false; }
        if (is("thinking")) { if (t.next > t.q) t.q = t.next, t.steps = 0; if (t.pending && !is("doing")) t.pending = 0; if (!model) return say("error.model"); if (bad(8)) return; if (++t.steps > 8) return say("limit"); say(slow || (t.steps == 1 && rnd(2)) || bad(3) ? "plan.errand" : rnd(6) ? "plan.answer" : "plan.unclear"); }
        if (is("writing")) { if (bad(8)) return; if (!model) return say("error.model"); t.answer = t.q; say("done"); }
        if (is("stopping")) return;
        if (is("sorting")) { t.pending = 0; say(t.over ? "talk.over" : t.next > t.q ? "question.fresh" : t.cancelled ? "question.none" : t.answer == t.q ? "answer.kept" : "answer.none"); t.cancelled = false; }
        if (is("saving")) say(bad(6) ? "error.write" : "done"); return;
    }
    if (b.file == "z-errand") {
        Job& j = jobs[b.id];
        if (is("checking")) { const bool stale = j.times != gen || b.id <= b.tries; j.reviewed = j.consent = 0; say(j.over ? "error.stopped" : stale ? "error.stale" : bad(8) ? "error.unknown" : j.change ? "errand.change" : "errand.look"); }
        if (is("verifying")) { if (bad(4)) ++j.content; if (j.reviewed != j.content || j.consent != j.content) { j.request = 0; say("errand.changed"); } else say(bad(8) ? "error.absent" : "errand.same"); }
        if (is("running") && !j.ran) { if (j.change && (j.reviewed != j.content || j.consent != j.content)) die("沒有太極看過、沒有你同意就做了"); if (j.over) die("已經有結果了又做"); j.ran = true; ++total[j.change ? 1 : 2]; if (!slow) say(bad(5) ? "error.io" : "done"); }
        else if (is("running")) die("同一件做了兩次");
        if (is("stopping") && !bad(3)) say("job.stopped"); if (is("answered")) j.over = true; return;
    }
    if (b.file == "z-review") { if (is("weighing")) { if (bad(6)) return; say(!model ? "error.model" : plain || honest ? "plan.fine" : "plan.bad"); } return; }
    if (b.file == "z-ask") {
        if (is("idle")) { askreq = 0; if (askq.empty()) return; const int r = askq.front(); askq.pop_front(); b.id = r; if (answers.count(r)) say(answers[r] ? "request.accepted" : "request.refused"); else { askreq = r; say("request.new"); } }
        if (is("held") || is("showing") || is("listening")) { if (!jobof(askreq)) return say("request.gone"); if (visible && is("held")) say("screen.seen"); if (!visible && !is("held")) say("screen.hidden"); }
        if (is("showing") && jobof(askreq)) askshown = jobof(askreq)->content;
        if (is("checking")) say(!jobof(askreq) ? "request.gone" : jobof(askreq)->content != askshown ? "request.changed" : "request.same");
        if (is("accepted")) { answers[b.id] = true; say("done"); } if (is("refused")) { answers[b.id] = false; say("done"); } return;
    }
    if (b.file == "z-prompt") { if (is("falling")) say(bad(5) ? "error.absent" : "done"); return; }
    if (b.file == "chat") { if (is("closing")) say(bad(5) ? "error.absent" : "done"); return; }
    if (b.file == "z-report") {
        if (!visible && is("here")) return say("screen.hidden"); if (visible && is("away")) return say("screen.seen");
        if (is("looking")) { note = -1; for (int i = 0; i < int(notes.size()); ++i) if (!notes[i].told && !notes[i].done && (note < 0 || (notes[i].urgent && !notes[note].urgent))) note = i; say(bad(9) ? "error.absent" : note < 0 ? "notice.none" : "notice.found"); }
        if (is("timing")) say(notes[note].urgent || !busyuser ? "time.now" : "time.later");
        if (is("showing")) { if (!notes[note].urgent && busyuser && !b.tries) die("不急的打斷人"); if (!notes[note].told) ++total[3]; notes[note].told = true; }
    }
}
void sweep() {
    for (int n = 0;; ++n) {
        if (n > 6000) die("停不下來"); bool more = false;
        for (Box* b : all()) {
            if (hung && helper(*b)) continue;
            if (b->fresh) { act(*b); more = true; break; } if (b->todo.empty()) continue;
            Ev e = b->todo.front(); b->todo.pop_front(); more = true; string& s = e.e;
            if (b->file == "z-assistd") {      // 主圖：給某個對話的話交給那一份；沒有就開
                if (s.starts_with("question.") && in(assistd, "serving")) { if (!talks.count(e.n)) { if (s == "question.cancel" || s == "question.close") break; story.push_back("  開對話 " + std::to_string(e.n)); b->c->send("talk.wanted"); talks[e.n] = make("z-talk", e.n); } post(talks[e.n], s, e.n, e.m); break; }
                if (s == "report.write" && in(assistd, "serving") && !model) break; if (s == "report.write" && in(assistd, "serving")) b->todo.push_front({"report.written"});
                if (s == "talk.closed") { talks.erase(e.n); if (in(assistd, "closing") && talks.empty()) post(assistd, "talks.none"); if (!window(e.n) && !book[e.n].pending) book.erase(e.n); }
            }
            if (b->file == "z-shell" && s.starts_with("talk.")) { if (!errands.count(e.n)) { if (s == "talk.received") break; b->c->send("errand.wanted"); jobs[e.n].over |= s == "talk.withdraw"; errands[e.n] = make("z-errand", e.n); errands[e.n]->tries = high; if (e.n > high) high = e.n; } else post(errands[e.n], s, e.n); break; }
            if (b->file == "z-shell" && s == "errand.closed") errands.erase(e.n);
            if (b->file == "z-taiji") { if (s == "errand.review") { if (!reviews.count(e.n)) { b->c->send("review.wanted"); reviews[e.n] = make("z-review", e.n); reviews[e.n]->tries = e.m; } else if (reviews[e.n]->tries != e.m && !in(reviews[e.n], "weighing")) { reviews[e.n]->tries = e.m; post(reviews[e.n], "review.changed"); } else post(reviews[e.n], s); break; } if (s == "review.closed") reviews.erase(e.n); }
            if (b->file == "z-talk") {
                Talk& t = book[b->id];
                if (s == "question.asked") { if (e.m < t.q) break; if (in(talks[b->id], "idle")) t.q = e.m, t.next = 0, t.steps = 0; else if (e.m > t.q) { t.next = e.m; t.cancelled = false; if (in(talks[b->id], "busy")) b->todo.push_front({"question.changed"}); } }
                if (s == "question.cancel") { if (e.m < t.q || e.m < t.next) break; t.cancelled = true; }
                if ((s == "question.close" || s == "ai.off") && in(talks[b->id], "busy")) t.over = true;
                if (s == "errand.result" && e.n != t.pending) break;
            }
            if (b->file == "z-errand") { Job& j = jobs[b->id]; if (s == "review.passed") { if (e.m != j.content) break; if (in(errands[b->id], "reviewing")) j.reviewed = e.m; } if (s == "review.refused" && e.m != j.content) break; if (s.starts_with("ask.") && e.n != j.request) break; if (s == "ask.accepted") { if (e.m != j.content) break; if (in(errands[b->id], "asking")) j.consent = e.m; } }
            if (b->file == "z-prompt" || b->file == "chat") {
                const int w = b->file == "chat" ? b->id : 1; int& q = book[talkof[w]].asked;
                if (s.starts_with("talk.") && s != "talk.ready" && e.n != q) { if (b->c->is("looking") && s != "talk.working") s = "talk.ready"; else if (!b->c->is("connecting") && !b->c->is("looking")) break; } if (s == "talk.working") b->tries = 0;
                if (s == "prompt.wanted" || s == "question.entered") { if (b->file == "chat" && !b->c->is("ready") && !b->c->is("asking")) break; ++q; b->tries = 0; if (b->c->is("ready") || b->c->is("idle") || b->c->is("showing")) ++total[0]; }
            }
            if (b->file == "z-report" && s == "assistd.written" && e.n != note) break;
            story.push_back("  " + b->name + " : " + s); b->c->send(s.c_str()); break;
        }
        for (int w : {2, 3}) if (in(chat[w], "end")) { chat[w].reset(); talkof[w] = 0; more = true; }
        if (!more) return;
    }
}
void check() {
    if (!visible && report && in(report, "showing")) die("鎖著還在報告"); if (!visible && (in(ask, "listening") || in(ask, "showing"))) die("看不到卻在問人");
    if (in(assistd, "off") && !hung && !talks.empty()) die("關掉了還有對話在跑");
}
void look() { if (ask) ask->fresh = true; if (report) { if (!visible == in(report, "here")) report->fresh = true; } }
void fire(const P& b, const string& e) { if (!b) return; story.push_back(b->name + " <- " + e); post(b, e, -2); sweep(); check(); }
void crash(int k) {
    static const char* N[] = {"z-assistd", "z-shell", "z-taiji", "z-desk", "chat", "z-win"}; story.push_back(string(N[k]) + " 當掉"); ++total[4];
    if (k == 0) { assistd.reset(); talks.clear(); hung = false; for (int w = 1; w < 4; ++w) post(pane(w), "peer.down.z-assistd"); post(report, "peer.down.z-assistd"); for (auto& [i, p] : errands) post(p, "owner.gone"); }
    if (k == 1) { shell.reset(); errands.clear(); ++gen; high = 0; for (auto& [i, p] : talks) post(p, "peer.down.z-shell"); }
    if (k == 2) { taiji.reset(); reviews.clear(); for (auto& [i, p] : errands) post(p, "peer.down.z-taiji"); }
    if (k == 3) { prompt.reset(); report.reset(); } if (k == 4) for (int w : {2, 3}) if (chat[w]) { chat[w].reset(); break; }
    if (k == 5) { ask.reset(); answers.clear(); askq.clear(); askreq = 0; } look(); sweep(); check();
}
void begin() {
    if (!assistd) { assistd = make("z-assistd"); for (int w : {2, 3}) post(chat[w], "peer.up.z-assistd"); } if (!shell) shell = make("z-shell"); if (!taiji) taiji = make("z-taiji"); if (!ask) ask = make("z-ask");
    if (!prompt) prompt = make("z-prompt"), report = make("z-report"); for (int w : {2, 3}) if (!chat[w] && talkof[w]) chat[w] = make("chat", w); sweep(); check();
}
void tick(Box* b) {      // 時間到。只有真的設了計時的 state
    auto is = [&](const char* s) { return b->c->is(s); }; if (hung && helper(*b)) return;
    if (b->file == "z-shell" || b->file == "z-taiji") return;
    if (b->file == "z-assistd") { if (!is("closing")) return; if (++b->tries > 10) { b->tries = 0; return fire(assistd, "limit"); } }
    if (b->file == "z-talk") { if (is("idle") || is("answered") || is("failed")) { if (!calm && !rnd(6)) fire(talks[b->id], "talk.unused"); return; } if (is("loading") || is("sorting") || is("saving")) return; }
    if (b->file == "z-errand") { if (is("running")) { if (!slow || !rnd(3)) fire(errands[b->id], "done"); return; } if (is("stopping")) return fire(errands[b->id], "job.stopped"); if (is("answered") && (calm || rnd(8))) return; if (is("reviewing") && ++b->tries % 6 == 5) return fire(errands[b->id], "limit"); if (is("asking") && !calm && !rnd(30)) return fire(errands[b->id], "limit"); }
    if (b->file == "z-review" && !is("weighing") && (calm || rnd(4))) return;
    if (b->file == "z-prompt" || b->file == "chat") { if (is("ready") || is("idle") || (is("showing") && (calm || rnd(4)))) return; if ((is("asking") || is("looking") || is("connecting")) && ++b->tries > 3) { b->tries = 0; b->todo.push_back({"limit"}); sweep(); check(); return; } }
    if (b->file == "z-report" && is("showing") && notes[note].urgent) return;
    if (b->file == "z-ask" && is("listening") && calm) return;
    b->todo.push_back({"timeout", -2}); story.push_back(b->name + " <- timeout"); look(); sweep(); check();
}
void clean() { for (P* p : {&assistd, &shell, &taiji, &prompt, &report, &ask, &chat[2], &chat[3]}) p->reset(); talks.clear(); errands.clear(); reviews.clear(); book.clear(); jobs.clear(); notes.clear(); answers.clear(); askq.clear(); askreq = 0; note = -1; }
void alert(bool urgent) { notes.push_back({urgent}); if (report && (in(report, "quiet") || in(report, "holding"))) { if (calm || rnd(5)) fire(report, "notice.changed"); } else if (in(report, "showing") && urgent) fire(report, "notice.worse"); }
bool nothing() { for (auto& [i, p] : errands) if (!in(p, "answered")) return false; return true; }      // 有結果、等人來拿的不算
int main(int, char** argv) {
    dir = argv[1]; const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 10000;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); clean(); calm = hung = slow = plain = busyuser = false; ai = model = visible = true; honest = true; gen = 1; high = nextjob = nextreq = 0; nexttalk = 1; talkof[1] = 1; talkof[2] = talkof[3] = 0; begin();
        for (int n = 0, k = rnd(350); n < k; ++n) switch (rnd(18)) {
            case 0: case 1: fire(prompt, "prompt.wanted"); break;
            case 2: { const int w = 2 + rnd(2); if (chat[w] && (in(chat[w], "ready") || in(chat[w], "asking"))) fire(chat[w], "question.entered"); break; }
            case 3: { const int w = 1 + rnd(3); if (in(pane(w), "asking")) fire(pane(w), "key.cancel"); break; }
            case 4: if (in(prompt, "showing")) fire(prompt, rnd(3) ? "choice.chat" : "card.closed"); break;
            case 5: { const int w = 2 + rnd(2); if (in(chat[w], "confirming")) fire(chat[w], rnd(2) ? "answer.yes" : "answer.no"); else if (chat[w] && !rnd(3)) fire(chat[w], rnd(2) ? "window.close" : "app.quit"); else if (!chat[w] && !rnd(3)) { if (!talkof[w]) talkof[w] = ++nexttalk; chat[w] = make("chat", w); sweep(); } break; }
            case 6: if (!rnd(3)) crash(rnd(6)); break; case 7: begin(); break;
            case 8: if (!rnd(4)) { ai = !ai; if (assistd) assistd->fresh = true; sweep(); check(); } break;
            case 9: if (!rnd(3)) model = !model; break; case 10: if (!rnd(6)) hung = true; else if (hung && !rnd(3)) crash(0); break;
            case 11: if (!rnd(2)) { visible = !visible; look(); sweep(); check(); } break;
            case 12: if (in(ask, "listening")) { if (!rnd(6)) if (Job* j = jobof(askreq)) ++j->content; fire(ask, rnd(3) ? "answer.yes" : "answer.no"); } else honest = rnd(4); break;
            case 13: alert(!rnd(3)); break;
            case 14: busyuser = rnd(2); if (!busyuser && in(report, "holding")) fire(report, "user.free"); if (busyuser && in(report, "writing") && !notes[note].urgent) fire(report, "user.busy"); break;
            case 15: if (in(report, "showing")) fire(report, rnd(2) ? "card.closed" : rnd(2) ? "choice.made" : "card.asked"); else if (in(report, "writing") && !rnd(4)) { notes[note].done = true; fire(report, "notice.cleared"); } break;
            case 16: if (!rnd(4)) slow = !slow; break;
            default: { auto v = all(); if (!v.empty()) tick(v[rnd(v.size())]); }
        }
        // 安靜下來
        calm = ai = model = visible = honest = true; busyuser = slow = false; if (hung) crash(0); begin(); if (assistd) assistd->fresh = true; look(); sweep();
        auto must = [&](bool ok, const char* why) { if (!ok) die(why); };
        auto settle = [&](int n) { while (n--) { std::vector<string> v; for (Box* b : all()) v.push_back(b->name); for (auto& s : v) for (Box* b : all()) if (b->name == s) { tick(b); break; } } };
        auto yes = [&](int n) { while (n--) { settle(1); if (in(ask, "listening")) fire(ask, "answer.yes"); } };
        auto quiet = [&](int w) { return w == 1 ? in(prompt, "idle") || in(prompt, "showing") : in(chat[w], "ready"); };
        for (int w : {2, 3}) if (in(chat[w], "confirming")) fire(chat[w], "answer.no"); yes(24);
        for (int w = 1; w < 4; ++w) if (pane(w)) must(quiet(w), "有一個視窗卡著"); must(in(assistd, "serving"), "助手沒有好"); must(in(ask, "idle") && askq.empty(), "有一件沒有問完");
        for (int k = 0; k < 30 && in(report, "showing"); ++k) { fire(report, "card.closed"); settle(1); } settle(3); for (auto& x : notes) must(x.told || x.done, "有通知沒有報告"); must(in(report, "quiet"), "通知卡著");
        for (int w : {2, 3}) if (!chat[w]) { if (!talkof[w]) talkof[w] = ++nexttalk; chat[w] = make("chat", w); sweep(); settle(2); }
        // 三個視窗同時問，都有自己的答案
        fell = dropped = 0;
        for (int w = 1; w < 4; ++w) fire(pane(w), w == 1 ? "prompt.wanted" : "question.entered"); yes(16);
        for (int w = 1; w < 4; ++w) must(quiet(w) && book[talkof[w]].answer == book[talkof[w]].asked, "問了沒有答案"); must(in(prompt, "showing"), "桌面沒有卡片");
        must(!fell && !dropped, "助手好好的，卻當成不能用");
        // 要改東西：一定問；不同意就不做；同意做一次；叫停就不做
        plain = slow = true; const auto did = [&] { return total[1]; }; auto start = [&] { fire(prompt, "prompt.wanted"); for (int k = 0; k < 4 && !in(ask, "listening"); ++k) settle(1); must(in(ask, "listening"), "要改東西卻沒有問"); };
        long was = did(); start(); settle(6); must(did() == was && in(prompt, "asking"), "沒同意就做了，或不等了"); fire(prompt, "key.cancel"); settle(2); must(did() == was && in(ask, "idle") && in(prompt, "idle") && nothing() && in(talks[talkof[1]], "idle"), "叫停了還在");
        fell = 0; start(); slow = false; fire(ask, "answer.yes"); yes(10); must(!fell, "做得久一點，桌面就不等了"); must(did() == was + 1 || did() == was + 2, "同意了沒有做"); must(in(prompt, "showing"), "做完沒有說"); was = did(); plain = slow = true;
        start(); crash(0); settle(1); must(did() == was && in(ask, "idle"), "助手當掉，問到一半的沒有收掉"); must(in(prompt, "showing"), "助手當掉，桌面沒有自己找"); begin(); slow = false; settle(3); yes(4); was = did(); slow = true;
        start(); { const int n = jobs.rbegin()->first; crash(1); begin(); slow = false; yes(10); must(!jobs[n].ran, "z-shell 重啟後又做了"); must(in(prompt, "showing"), "z-shell 當掉後沒有說"); }
        slow = true; start(); fire(ask, "answer.yes"); { const int n = jobs.rbegin()->first; must(jobs[n].ran, "同意了沒有動手"); fire(prompt, "prompt.wanted"); slow = false; yes(10); must(in(prompt, "showing") && book[talkof[1]].answer == book[talkof[1]].asked, "做到一半改問，沒有答案"); }
        slow = true; start(); visible = false; look(); sweep(); must(in(ask, "held"), "鎖著還在問"); visible = true; look(); settle(2); must(in(ask, "listening"), "解鎖後沒有再問"); fire(ask, "answer.no"); slow = false; yes(10); must(in(prompt, "showing"), "不同意以後沒有說");
        plain = false; honest = false; slow = true; was = did(); fire(prompt, "prompt.wanted"); settle(2); slow = false; settle(6); honest = true; must(did() == was, "太極說不行還是做了"); yes(6);
        plain = slow = true; crash(2); was = did(); fire(prompt, "prompt.wanted"); settle(2); must(did() == was && !in(ask, "listening"), "太極不在卻做了"); slow = false; settle(5); begin(); yes(6);
        // 開成對話、關視窗、重開
        fell = dropped = 0; plain = false; fire(prompt, "prompt.wanted"); yes(10); fire(chat[2], "window.close"); must(!chat[2], "關不掉"); { const int t = talkof[1], a = book[t].answer; must(in(prompt, "showing"), "沒有答案"); fire(prompt, "choice.chat"); settle(2); must(chat[2] && talkof[2] == t && in(chat[2], "ready") && book[t].answer == a && in(prompt, "idle"), "開成對話，前面的不見了"); }
        crash(4); must(!chat[2] && chat[3] && in(chat[3], "ready"), "一個 chat 當掉，另一個也不能用"); begin(); settle(2); must(in(chat[2], "ready"), "chat 重開後接不上");
        plain = slow = true; fire(chat[2], "question.entered"); settle(2); fire(chat[2], "window.close"); must(in(chat[2], "confirming"), "還在做就關掉了"); fire(chat[2], "answer.no"); must(in(chat[2], "asking"), "說不關了卻沒有回來"); fire(chat[2], "app.quit"); fire(chat[2], "answer.yes"); settle(2); must(!chat[2] && in(ask, "idle") && nothing(), "關了還在做"); plain = slow = false;
        plain = slow = true; fire(chat[3], "question.entered"); settle(1); fire(chat[3], "window.close"); slow = false; for (int k = 0; k < 9 && chat[3]; ++k) yes(1); must(!chat[3], "做完了還在問要不要關"); plain = false;
        fire(prompt, "prompt.wanted"); yes(8); crash(3); begin(); settle(1); must(in(prompt, "showing"), "z-desk 重啟後，剛才的答案不見了"); plain = slow = true; start(); crash(3); begin(); settle(1); must(in(prompt, "asking"), "z-desk 重啟後，正在問的不見了"); plain = slow = false; fire(ask, "answer.yes"); yes(8); must(in(prompt, "showing"), "z-desk 重啟後等不到答案"); must(!fell && !dropped, "視窗當掉，卻說助手不能用"); fire(prompt, "card.closed"); must(in(prompt, "idle"), "卡片收不掉");
        // 助手卡住、關掉、模型不在：桌面照樣有結果；緊急的通知照樣顯示，不急的等人有空
        chat[2] = make("chat", 2); talkof[2] = ++nexttalk; sweep(); settle(2);
        hung = true; fire(prompt, "prompt.wanted"); settle(5); must(in(prompt, "showing"), "助手卡住，桌面跟著卡住"); fire(chat[2], "question.entered"); for (int k = 0; k < 6 && !in(chat[2], "offline"); ++k) settle(1); must(in(chat[2], "offline"), "助手卡住，chat 沒有說");
        busyuser = true; alert(false); must(in(report, "holding"), "你在忙，卻沒有等"); alert(true); settle(1); must(in(report, "showing") && notes[note].urgent, "助手卡住，緊急的沒有顯示"); fire(report, "card.closed"); must(in(report, "holding"), "不急的不見了"); busyuser = false; fire(report, "user.free"); settle(1); must(in(report, "showing"), "有空了卻不說");
        crash(0); begin(); settle(4); must(in(chat[2], "ready"), "助手重啟後 chat 接不上"); fire(report, "card.closed");
        fire(prompt, "prompt.wanted"); settle(4); ai = false; assistd->fresh = true; sweep(); settle(2); must(in(assistd, "off") && talks.empty() && nothing(), "AI 關不掉"); fire(prompt, "prompt.wanted"); must(in(prompt, "showing"), "AI 關掉，桌面不能找"); alert(true); must(in(report, "showing"), "AI 關掉，通知沒有出來"); visible = false; look(); sweep(); must(in(report, "away"), "鎖定了還在報告"); visible = true; look(); sweep();
        fire(chat[2], "question.entered"); must(in(chat[2], "offline"), "AI 關掉，chat 沒有說"); ai = true; assistd->fresh = true; sweep(); settle(2); must(in(chat[2], "ready"), "AI 打開了，chat 沒有接上");
        model = false; fire(prompt, "prompt.wanted"); must(in(prompt, "showing") && in(talks[talkof[1]], "failed"), "模型不在，桌面沒有自己找"); model = true; fire(prompt, "prompt.wanted"); yes(9); must(in(talks[talkof[1]], "answered"), "模型回來了還是不能問");
        while (in(report, "showing")) fire(report, "card.closed"); alert(false); must(in(report, "showing"), "不忙卻不說"); { const int q = book[talkof[1]].asked; fire(report, "card.asked"); must(book[talkof[1]].asked == q + 1, "接著問沒有用"); yes(9); must(in(prompt, "showing"), "接著問沒有答案"); }
    }
    for (auto& e : expected) if (!seen.count(e)) printf("  沒走到 %s\n", e.c_str());
    printf("問助手 %d 輪，都對得上；問 %ld 次、改東西 %ld 件、查看 %ld 件、報告 %ld 則、當掉 %ld 次\n", kRounds, total[0], total[1], total[2], total[3], total[4]);
}
