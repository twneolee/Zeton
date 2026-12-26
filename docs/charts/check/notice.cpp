// 通知管理者（P16b）：z-noticed、每件事一份 z-notice、往外送的 z-courier。五支服務各有一頁出事頁（在服務外面），z-init 的工作表也在外面。
// 隨機出事、自己好、又發生、兩個終端機搶著按、做不成、z-noticed 當掉、資料分區不見、斷網、送太多。
// 隨時檢查：沒有人按就不會動手、同一件不會同時做兩次、已經好了的不做、一小時不超過 10 則、關著就不往外送；安靜下來後每件出事的剛好一則、沒有卡著、該送的都送了、每個決定都有案例。
#include <zeton/scxml/arena.h>
#include <zeton/scxml/chart.h>
#include <algorithm>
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

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 8);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen, expected;
std::vector<string> story;
bool calm;
struct Box { string name, file; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> todo; bool fresh = false; int id = 0; };
using P = std::unique_ptr<Box>;
constexpr int kSrc = 5;
struct Alert { bool standing = false; int times = 0, level = 0, kind = 0; } alert_[kSrc];         // 出事頁：現在有沒有、第幾次、多急
struct Job { int src; int state; bool asked; };                                                    // z-init 的工作：0 做中、1 成功、2 失敗
std::map<int, Job> jobs; int nextjob;
struct Rec { int src; string at = "new"; int seen_ = 0, count = 0, job = 0, level = 0, shown = 0, chosen = 0, saw = 0; bool mailed = false, muted = false; };
std::map<int, Rec> live, disk; int nextid;          // 記憶體裡的、磁碟上的
std::map<int, P> notes; P top, courier; std::set<int> queue_, dqueue;      // 排著要送的（和紀錄一起存）
bool mounted, net, on; int hour, sentids; long total[6]; std::set<int> sent; int filed, decided, cases;

bool in(const P& b, const char* s) { return b && b->c && b->c->is(s); }
string where(const Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
std::vector<Box*> all() { std::vector<Box*> v; if (top) v.push_back(top.get()); if (courier) v.push_back(courier.get()); for (auto& [i, b] : notes) v.push_back(b.get()); return v; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str()); for (size_t i = story.size() > 60 ? story.size() - 60 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : all()) printf("  [%s]%s 哪支 %d\n", b->name.c_str(), where(*b).c_str(), b->id ? live[b->id].src : -1);
    for (int i = 0; i < kSrc; ++i) printf("  出事 %d：%d 第 %d 次\n", i, alert_[i].standing, alert_[i].times); exit(1);
}
void post(const P& b, const string& e) { if (b) b->todo.push_back(e); }
bool store() { if (!mounted) return false; disk = live; dqueue = queue_; return true; }
void save() { if (!store() && in(top, "serving")) post(top, "error.write"); }
P make(const string& file, int id = 0) {
    P p = std::make_unique<Box>(); Box& b = *p; b.file = file; b.name = file + (id ? std::to_string(id) : ""); b.id = id;
    string& s = texts[file]; if (s.empty()) { std::ifstream f(dir + "/next/" + file + ".scxml"); if (!f) f.open(dir + "/" + file + ".scxml"); std::stringstream q; q << f.rdbuf(); s = q.str(); }
    constexpr size_t kMem = 64 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8); b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), kMem, 0}; b.c = Chart::create(b.arena);
    Hooks h; h.ctx = &b;
    h.send = [](void* x, int, const char* e, const char* t) { Box& b = *static_cast<Box*>(x); if (!strcmp(t, "#_courier")) { if (on) queue_.insert(b.id); post(courier, e); } else post(top, e); };
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; b.fresh = true; seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); };
    const char* err = nullptr; if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(file + "." + b.c->state_id(k));
    b.c->start(); return p;
}
bool bad(unsigned n) { return !calm && !rnd(n); }
void look() {      // z-noticed 看出事頁
    if (!in(top, "serving") && !in(top, "unsaved")) return;
    for (int i = 0; i < kSrc; ++i) {
        int id = 0; for (auto& [k, r] : live) if (r.src == i && r.at != "filed") id = k;
        if (!id && alert_[i].standing) { id = ++nextid; live[id] = Rec{i}; live[id].seen_ = alert_[i].times; live[id].count = 1; story.push_back("新的一件：哪支 " + std::to_string(i)); post(top, "alert.found"); notes[id] = make("z-notice", id); ++total[0]; }
        else if (id && live[id].seen_ != alert_[i].times) { live[id].count += alert_[i].times - live[id].seen_; live[id].seen_ = alert_[i].times; post(notes[id], alert_[i].level > live[id].shown ? "alert.worse" : live[id].at == "quiet" && live[id].count > 5 ? "limit" : "alert.again"); }
        else if (id && live[id].at == "quiet" && live[id].count > 5 && alert_[i].standing) post(notes[id], "limit");
        else if (id && alert_[i].standing && alert_[i].level > live[id].shown && (live[id].at == "quiet" || live[id].at == "waiting")) post(notes[id], "alert.worse");   // 忙的時候漏看的
        if (id && live[id].at == "waiting" && !alert_[i].standing) post(notes[id], "alert.cleared");
    }
}
void act(Box& b) {
    b.fresh = false; auto say = [&](const string& e) { b.todo.push_back(e); }; auto is = [&](const char* s) { return b.c->is(s); };
    if (b.file == "z-noticed") {
        auto open = [&] { for (auto& [k, r] : live) if (!notes.count(k)) notes[k] = make("z-notice", k); };
        if (is("loading")) { if (!mounted) say("error.absent"); else if (bad(20)) { disk.clear(); dqueue.clear(); say("error.damaged"); } else { live = disk; queue_ = dqueue; for (auto& [k, r] : live) nextid = std::max(nextid, k); open(); say("done"); } }
        if (is("saving")) {   // 磁碟上有上次留下的：同一件留磁碟上那份，它記得做到哪裡
            if (!mounted) { say("error.absent"); return; }
            for (auto& [k, r] : disk) { bool dup = false; for (auto& [k2, r2] : live) dup |= k2 == k; if (dup || r.at == "filed") continue; for (auto it = live.begin(); it != live.end();) if (it->second.src == r.src && it->second.at != "acting") { queue_.erase(it->first); notes.erase(it->first); it = live.erase(it); } else ++it; bool same = false; for (auto& [k2, r2] : live) same |= r2.src == r.src; if (!same) live[k] = r; if (!same && dqueue.count(k)) queue_.insert(k); }
            if (!on) queue_.clear(); else if (!queue_.empty()) post(courier, "mail.wanted");
            open(); store(); say("done");
        }
        return;
    }
    if (b.file == "z-courier") {
        if (is("off")) { queue_.clear(); if (on) say("courier.wanted"); }
        if (is("idle") && !queue_.empty()) say("mail.pending");
        if (is("sending")) {
            for (auto it = queue_.begin(); it != queue_.end();) if (!live.count(*it) || (live[*it].at != "waiting" && live[*it].at != "new")) it = queue_.erase(it); else ++it;   // 處理好的不送
            if (queue_.empty()) say("done"); else if (hour >= 10) say("limit"); else if (!net) say("error.offline"); else if (bad(12)) say("error.rejected"); else if (bad(8)) say("error.lost");
            else { if (!on) die("關著卻往外送"); if (++hour > 10) die("一小時送太多則"); if (hour == 10) { for (int q : queue_) sent.insert(q), live[q].mailed = true; queue_.clear(); } else { const int q = *queue_.begin(); queue_.erase(q); sent.insert(q); live[q].mailed = true; } ++total[1]; save(); say("done"); }
        }
        return;
    }
    Rec& r = live[b.id]; Alert& a = alert_[r.src]; auto at = [&](const char* s) { r.at = s; save(); };
    if (is("adopt")) { say("notice." + r.at); return; }
    if (is("judging")) { r.at = "new"; r.level = a.level; r.shown = a.standing ? a.level : 0; say(!a.standing || r.muted || (a.level == 0 && r.count <= 5) ? "level.quiet" : a.level == 2 ? "level.urgent" : "level.show"); }
    if (is("quiet")) at("quiet");
    if (is("waiting")) { at("waiting"); if (!a.standing) say("alert.cleared"); }
    if (is("checking")) { if (!r.chosen) die("沒有人按就要動手"); if (!a.standing) say("alert.cleared"); else if (r.saw != a.kind) say("alert.changed"); else say("alert.standing"); }
    if (is("acting")) {
        if (r.at != "acting") { r.job = ++nextjob; at("acting"); if (bad(10)) return;   // 記好了，還沒交出去就當掉
            for (auto& [k, j] : jobs) if (j.src == r.src && j.state == 0) { say("job.failed"); return; }   // z-init 說正在做
            if (!r.chosen) die("沒有人按就動手"); if (!a.standing) die("已經好了還去做"); jobs[r.job] = Job{r.src, 0, true}; ++total[2]; }
    }
    if (is("watching")) { if (r.at == "acting") ++decided; at("watching"); r.chosen = 0; }
    if (is("filed")) r.at = "filed";
}
void sweep() {
    for (int n = 0;; ++n) {
        if (n > 3000) die("停不下來"); bool more = false;
        for (Box* b : all()) if (b->fresh) { act(*b); more = true; break; } else if (!b->todo.empty()) { string e = b->todo.front(); b->todo.pop_front(); story.push_back("  " + b->name + " : " + e); b->c->send(e.c_str()); more = true; break; }
        if (more) continue;
        for (auto it = notes.begin(); it != notes.end();) if (in(it->second, "filed")) { ++cases; live.erase(it->first); queue_.erase(it->first); it = notes.erase(it); save(); more = true; } else ++it;
        if (!more) return;
    }
}
void fire(const P& b, const string& e) { if (!b) return; story.push_back(b->name + " <- " + e); b->c->send(e.c_str()); sweep(); }
void ask() { for (auto& [k, b] : notes) if (in(b, "acting")) { auto it = jobs.find(live[k].job); fire(b, it == jobs.end() ? "error.job" : it->second.state == 1 ? "job.done" : it->second.state == 2 ? "job.failed" : "nothing"); return; } }
void press(int id, bool ignore) { auto it = notes.find(id); if (it == notes.end() || !in(it->second, "waiting")) return; live[id].chosen = ignore ? 0 : 1; live[id].saw = alert_[live[id].src].kind; if (!calm && !rnd(8)) alert_[live[id].src].kind = rnd(2); fire(it->second, ignore ? "choice.ignore" : "choice.made"); }
void crash() { story.push_back("z-noticed 當掉"); top.reset(); courier.reset(); notes.clear(); live.clear(); queue_.clear(); }
void begin() { top = make("z-noticed"); sweep(); courier = make("z-courier"); sweep(); }
int main(int, char** argv) {
    dir = argv[1]; const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 10000; int acted = 0;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); notes.clear(); live.clear(); disk.clear(); jobs.clear(); queue_.clear(); dqueue.clear(); sent.clear(); calm = false; nextid = nextjob = 0; hour = rnd(11); mounted = rnd(4); net = rnd(4); on = rnd(4); for (auto& a : alert_) a = Alert{}; courier.reset(); begin();
        for (int n = 0, k = rnd(350); n < k; ++n) {
            const int i = rnd(kSrc); Alert& a = alert_[i];
            switch (rnd(18)) {
                case 0: case 1: if (!a.standing) { a.standing = true; a.level = rnd(3); a.kind = rnd(2); } ++a.times; break;
                case 2: if (!rnd(3)) a.standing = false; break;
                case 3: case 4: case 5: look(); sweep(); break;
                case 6: case 7: if (!notes.empty()) press(std::next(notes.begin(), rnd(notes.size()))->first, !rnd(4)); break;
                case 8: case 9: for (auto& [k2, j] : jobs) if (j.state == 0) { j.state = rnd(3) ? 1 : 2; if (j.state == 1) alert_[j.src].standing = false; break; } break;
                case 10: case 11: ask(); break;
                case 12: if (!rnd(5) && top) crash(); else if (!top) begin(); break;
                case 13: if (!rnd(4)) mounted = !mounted; break;
                case 14: if (!rnd(4)) net = !net; break;
                case 15: if (!rnd(6)) { on = !on; fire(courier, on ? "cmd.notify_on" : "cmd.notify_off"); } break;
                case 16: hour = rnd(4) ? hour : 0; if (courier && !(in(courier, "resting") && hour >= 10)) fire(courier, "timeout"); break;
                default: { auto v = all(); if (v.empty()) break; Box* b = v[rnd(v.size())]; if (b->file == "z-notice" && rnd(4)) break; if (b->file == "z-courier") break; story.push_back(b->name + " <- timeout"); b->c->send("timeout"); sweep(); }
            }
            if (top) for (auto& [k2, b] : notes) for (auto& [k3, c] : notes) if (k2 < k3 && live[k2].src == live[k3].src) die("同一件事有兩則");
            std::map<int, int> busy; for (auto& [k2, j] : jobs) if (j.state == 0 && ++busy[j.src] > 1) die("同一件同時做兩次");
        }
        calm = true; mounted = net = true; if (!top) begin(); for (auto& [k, j] : jobs) if (j.state == 0) { j.state = 1; alert_[j.src].standing = false; }
        for (int k = 0; k < 8; ++k) { fire(top, "timeout"); look(); sweep(); for (int n = 0; n < 8; ++n) ask(); hour = 0; fire(courier, "timeout"); }
        if (!in(top, "serving")) die("主圖沒有好"); if (!in(courier, on ? "idle" : "off")) die("往外送的卡住了");
        for (int i = 0; i < kSrc; ++i) { int n = 0; for (auto& [k, r] : live) n += r.src == i; if (alert_[i].standing && n != 1) die("出事了卻不是剛好一則"); }
        for (auto& [k, b] : notes) if (in(b, "acting") || in(b, "checking") || in(b, "judging")) die("有一件卡著"); else if (in(b, "waiting") && !alert_[live[k].src].standing) die("已經好了還在問人");
        for (auto& [k, r] : live) if (alert_[r.src].standing && (r.at == "waiting" || r.at == "quiet") && r.shown < alert_[r.src].level) die("變嚴重了卻沒有重新通知"); else if (r.at == "quiet" && r.count > 5 && alert_[r.src].standing) die("小事一直發生卻不通知");
        if (disk.size() != live.size()) die("沒有存好"); if (!queue_.empty()) die("還有沒送的");
        for (auto& [k, b] : notes) if (in(b, "waiting")) { press(k, false); for (auto& [k2, j] : jobs) if (j.state == 0) { j.state = 1; alert_[j.src].standing = false; } ask(); if (!in(b, "watching")) die("按了卻沒有做完"); ++acted; }
        if (on) { auto& a = alert_[0]; if (!a.standing) { a.standing = true; ++a.times; a.level = 2; hour = 0; const long was = total[1]; look(); sweep(); bool q = false; for (auto& [k, x] : live) q |= x.src == 0 && x.at == "waiting"; if (!q || total[1] == was) die("很急的事沒有送出去"); } }
    }
    if (!total[1]) die("一則都沒有往外送");
    for (auto& e : expected) if (!seen.count(e)) printf("  沒走到 %s\n", e.c_str());
    printf("通知管理者 %d 輪，都對得上；%ld 件，往外送 %ld 則，照決定做了 %ld 次\n", kRounds, total[0], total[1], total[2]);
}
