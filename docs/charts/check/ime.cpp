// 輸入法（A5b、A5g）：z-imed、z-compose、每種一份 z-engine 和它的 z-ime（1 注音：一次一句；2 大易：一次一字；3 匯入的），還有 z-import-table 和試用的那支 z-ime。
// 兩個按鍵組一個字；有的只有一個字直接送出，有的要選。每個字記著是第幾次按的、在哪一格按的。
// 隨機：換格、換到密碼格、切換輸入法、每一支當掉、詞庫壞掉、匯入好的和壞的表、漏掉 event。
// 隨時檢查：字只會出現在當初打的那一格、照順序、不重複；密碼格的按鍵不會進來；沒按「加入」清單就不變；壞的表加不進去。
// 安靜下來後：每一種都打得出對的字，一個不少；打到一半換格，已成字的留在原本那格；匯入一定會結束。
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

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 3);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen, expected;
std::vector<string> story;
bool calm;
struct Box { string name, file; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> todo; bool fresh = false; int id = 0; };
using P = std::unique_ptr<Box>;
constexpr int kM = 4, kF = 5;             // 輸入法 1–3（0 是英文）；格子 1–4，4 是密碼
P imed, comp, eng[kM], ime[kM], imp, spare;
struct Key { int id, field, method; bool enter; };
std::deque<Key> keys;                     // z-win 給 z-imed 的佇列
std::vector<int> outp[kF]; int typedin[1 << 16];     // 每一格出來的字（用第一個鍵的編號代表）
bool winup, badfile[kM], installed3, goodtable, answered; int lang[kF], now, curf, curm, nextid, half, tries; std::vector<int> conv; int added; long total[6]; bool warn;

bool in(const P& b, const char* s) { return b && b->c && b->c->is(s); }
string where(const Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
std::vector<Box*> all() { std::vector<Box*> v; for (P* p : {&imed, &comp, &eng[1], &eng[2], &eng[3], &ime[1], &ime[2], &ime[3], &imp, &spare}) if (*p) v.push_back(p->get()); return v; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str()); for (size_t i = story.size() > 60 ? story.size() - 60 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : all()) printf("  [%s]%s\n", b->name.c_str(), where(*b).c_str()); printf("  格 %d 用 %d；z-imed 以為 %d %d；佇列 %zu\n", now, lang[now], curf, curm, keys.size()); exit(1);
}
void post(const P& b, const string& e) { if (b) b->todo.push_back(e); }
void lossy(const P& b, const string& e) { if (calm || rnd(10)) post(b, e); }
void emit(int field, int id) {
    if (field < 1 || field > 3) die("字送到不該去的地方"); if (typedin[id & 65535] != field) die("字跑到別的格子");
    if (!outp[field].empty() && outp[field].back() >= id) die("字重複或順序不對"); outp[field].push_back(id); ++total[0];
}
void out(void* x, int, const char* e, const char* t) {
    Box& b = *static_cast<Box*>(x); const string to = t, ev = e;
    if (to == "#_compose") { if (b.file == "z-engine" && b.id != curm) return; return post(comp, ev); }   // 別種輸入法說的不算
    if (to == "#_engine") { if (curm) post(eng[curm], ev); return; }
    if (to == "#_peer") return lossy(b.file == "z-import-table" ? spare : ime[b.id], ev);
    if (to == "#_parent") return post(imed, ev);
    if (to == "#z-imed") return lossy(b.id ? eng[b.id] : imp, ev);
    if (to == "#z-win" && winup && now) lossy(imed, "win.focus");
}
P make(const string& file, const string& name, int id = 0) {
    P p = std::make_unique<Box>(); Box& b = *p; b.file = file; b.name = name; b.id = id;
    string& s = texts[file]; if (s.empty()) { std::ifstream f(dir + "/next/" + file + ".scxml"); if (!f) f.open(dir + "/" + file + ".scxml"); std::stringstream q; q << f.rdbuf(); s = q.str(); }
    constexpr size_t kMem = 64 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8); b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), kMem, 0}; b.c = Chart::create(b.arena);
    Hooks h; h.ctx = &b; h.send = out;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; b.fresh = true; seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); };
    const char* err = nullptr; if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(file + "." + b.c->state_id(k));
    b.c->start(); return p;
}
bool bad(unsigned n) { return !calm && !rnd(n); }
void drop() { conv.clear(); half = 0; }
void act(Box& b) {
    b.fresh = false; auto say = [&](const char* e) { b.todo.push_front(e); }; auto is = [&](const char* s) { return b.c->is(s); };
    if (b.file == "z-imed") { if (is("loading")) say(bad(6) ? "error.absent" : "done"); if (is("saving")) say(bad(6) ? "error.write" : "done"); return; }
    if (b.file == "z-compose") {
        if (is("looking")) { drop(); curf = winup ? now : 0; curm = curf ? lang[curf] : 0; if (curf == 4) curf = curm = 0; while (!keys.empty() && keys.front().field != curf) { if (!keys.front().method && !keys.front().enter) emit(keys.front().field, keys.front().id); keys.pop_front(); } say(!curf ? "focus.none" : !curm ? "focus.direct" : "focus.ime"); }
        if (is("waiting")) drop(); if (is("empty") && (half || !conv.empty())) die("沒有清乾淨");
        if (is("committing")) { for (int c : conv) emit(curf, c); conv.clear(); say(half ? "text.left" : "done"); }
        if (is("settling")) { if (bad(6)) return; for (int c : conv) emit(curf, c); drop(); say("done"); } return;
    }
    if (b.file == "z-engine") { if (is("starting") && !ime[b.id]) ime[b.id] = make("z-ime", "輸入法" + std::to_string(b.id), b.id); if (is("off")) ime[b.id].reset(); return; }
    if (b.file == "z-ime") { if (is("loading")) say(b.id ? (badfile[b.id] ? "error.format" : bad(9) ? "error.learned" : "done") : goodtable ? "done" : "error.format"); if (is("saving")) say(bad(5) ? "error.write" : "done"); return; }
    if (is("reading")) say(bad(8) ? "error.encoding" : "done"); if (is("trying") && !spare) spare = make("z-ime", "試用的");
    if (is("saving")) { if (!answered) die("沒按加入就存"); if (!goodtable) die("壞的表要加進去"); say(bad(6) ? "error.write" : "done"); }
    if (is("adding")) { installed3 = true; ++added; post(imed, "list.changed"); say("done"); } if (is("refused")) say("done");
}
bool type() {        // 收一個鍵。回傳有沒有做事
    if (!comp || keys.empty()) return false; Key k = keys.front();
    if (k.field == 4) die("密碼進了輸入法");
    if (k.field != curf || k.method != curm) { if (in(comp, "settling") || in(comp, "committing")) return false; if (k.field != now || k.method != lang[now]) { if (!k.method && !k.enter) { if (in(comp, "active") && !in(comp, "empty")) { post(comp, "focus.changed"); return true; } emit(k.field, k.id); } keys.pop_front(); return true; } if (in(comp, "looking")) return false; post(comp, "focus.changed"); warn = true; return true; }
    if (in(comp, "failed") || in(comp, "direct")) { keys.pop_front(); if (!k.enter) emit(k.field, k.id); return true; }
    if (!in(comp, "empty") && !in(comp, "composing") && !in(comp, "picking")) return false;
    keys.pop_front();
    if (in(comp, "picking")) { conv.push_back(half); half = 0; post(comp, curm == 1 && conv.size() < 3 ? "text.picked" : "text.finished"); return true; }
    if (k.enter) { if (in(comp, "composing")) { half = 0; post(comp, conv.empty() ? "text.cleared" : "text.finished"); } return true; }
    if (in(comp, "empty")) { half = k.id; post(comp, "text.started"); return true; }
    if (!half) { half = k.id; return true; }
    if (half % 3 == 0) { post(comp, "text.choices"); return true; }
    conv.push_back(half); half = 0; if (curm != 1 || conv.size() >= 3) post(comp, "text.finished"); return true;
}
void sweep() {
    for (int n = 0;; ++n) {
        if (n > 4000) die("停不下來"); bool more = false;
        for (Box* b : all()) if (b->fresh) { act(*b); more = true; break; } else if (!b->todo.empty()) {
            string e = b->todo.front(); b->todo.pop_front(); more = true; story.push_back("  " + b->name + " : " + e); b->c->send(e.c_str());
            if (e == "import_table.closed") { imp.reset(); spare.reset(); } break; }
        if (more) continue; if (!type()) return;
    }
}
void fire(const P& b, const string& e) { if (!b) return; story.push_back(b->name + " <- " + e); b->c->send(e.c_str()); sweep(); }
void focus() { if (winup) lossy(imed, "win.focus"); sweep(); }
void press(bool enter = false) {
    if (!winup || !now) return; const int id = ++nextid; if (now == 4) return; if (!enter) typedin[id & 65535] = now;
    const bool pend = imed && (!keys.empty() || (curf == now && in(comp, "active")));      // 這一格還有沒收好的：英文也排同一條
    if (!imed || (!lang[now] && !pend)) { if (!enter) emit(now, id); return; }      // 英文，或 z-imed 不在：z-win 自己處理
    keys.push_back({id, now, lang[now], enter}); story.push_back("  按 " + std::to_string(id) + " 在 " + std::to_string(now)); sweep();
}
void begin() { if (imed) return; imed = make("z-imed", "z-imed"); curf = curm = 0; comp = make("z-compose", "z-compose"); for (int m = 1; m < kM; ++m) eng[m] = make("z-engine", "引擎" + std::to_string(m), m); sweep(); }
void crash(int k) {
    story.push_back("當掉 " + std::to_string(k)); ++total[1];
    if (k == 0) { imed.reset(); comp.reset(); imp.reset(); spare.reset(); for (int m = 1; m < kM; ++m) eng[m].reset(), ime[m].reset(); keys.clear(); drop(); }
    else if (k < kM) { if (!ime[k]) return; ime[k].reset(); if (k == curm) drop(); post(eng[k], "peer.down"); sweep(); if (eng[k] && in(eng[k], "on")) { ime[k] = make("z-ime", "輸入法" + std::to_string(k), k); post(eng[k], "peer.up"); } }
    else if (k == 4) { if (!spare) return; spare.reset(); post(imp, "peer.down"); sweep(); if (in(imp, "trying")) { spare = make("z-ime", "試用的"); post(imp, "peer.up"); } }
    else { winup = false; now = 0; post(imed, "peer.down.z-win"); }
    sweep();
}
void tick(Box* b) {
    const string f = b->file; if (f == "z-imed") { focus(); return; }
    if (f == "z-compose" && !(in(comp, "waiting") || in(comp, "settling") || in(comp, "failed"))) return; if (f == "z-compose" && in(comp, "waiting") && ++tries < 3) return; tries = 0;
    if (f == "z-ime") return; if (f == "z-engine" && !b->c->is("starting") && !b->c->is("failed")) return;
    if (f == "z-import-table" && in(imp, "previewing") && calm) return; story.push_back(b->name + " <- timeout"); b->c->send("timeout"); sweep();
}
int main(int, char** argv) {
    dir = argv[1]; const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 10000;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); for (Box* b : all()) (void)b; imed.reset(); comp.reset(); imp.reset(); spare.reset(); for (int m = 0; m < kM; ++m) eng[m].reset(), ime[m].reset(), badfile[m] = !rnd(5); keys.clear(); drop(); for (auto& o : outp) o.clear();
        calm = installed3 = answered = false; winup = true; now = 1; nextid = tries = added = 0; for (int f = 0; f < kF; ++f) lang[f] = f == 4 ? 0 : rnd(3); begin(); focus();
        for (int n = 0, k = rnd(300); n < k; ++n) switch (rnd(16)) {
            case 0: if (winup) { now = rnd(kF); post(comp && !rnd(3) ? comp : comp, ""); if (comp) comp->todo.pop_back(); focus(); } break;
            case 1: if (winup && now && now < 4) { lang[now] = rnd(installed3 ? 4 : 3); focus(); } break;
            case 2: case 3: case 4: case 5: case 6: press(); break; case 7: press(true); break;
            case 8: if (!rnd(5)) crash(rnd(6)); break; case 9: begin(); if (!winup && !rnd(2)) { winup = true; now = 1 + rnd(4); if (imed) post(imed, "peer.up.z-win"); focus(); } break;
            case 10: if (!rnd(4)) { const int m = 1 + rnd(3); badfile[m] = rnd(2); fire(ime[m], "file.changed"); } break;
            case 11: if (imed && !imp && !rnd(3)) { goodtable = rnd(2); answered = false; post(imed, "import.wanted"); imp = make("z-import-table", "匯入"); sweep(); } break;
            case 12: if (in(imp, "previewing")) { const bool y = rnd(2); const int was = added; if (y) answered = true; fire(imp, y ? "answer.yes" : "answer.no"); if (!y && added != was) die("說不要卻加進去了"); } else if (!rnd(6)) fire(comp, "key.cancel"), (in(comp, "composing") && !half && conv.empty()) ? (void)fire(comp, "text.cleared") : (void)0; break;
            case 13: { const int m = 1 + rnd(3); if (m != curm && !rnd(4)) fire(eng[m], "engine.unused"); else if (ime[m] && !rnd(3)) fire(ime[m], "words.changed"); break; }
            default: { auto v = all(); if (!v.empty()) tick(v[rnd(v.size())]); } }
        calm = true; for (int m = 1; m < kM; ++m) badfile[m] = false; begin(); if (!winup) { winup = true; post(imed, "peer.up.z-win"); } for (int m = 1; m < kM; ++m) fire(ime[m], "file.changed");
        auto settle = [&](int n) { while (n--) { std::vector<string> v; for (Box* b : all()) v.push_back(b->name); for (auto& s : v) for (Box* b : all()) if (b->name == s) { tick(b); break; } } };
        now = 4; focus(); settle(3); if (!in(comp, "away")) die("在密碼格卻沒有收起來"); if (imp) { settle(12); if (imp) fire(imp, "limit"); if (in(imp, "previewing")) fire(imp, "key.cancel"); if (imp) die("匯入沒有結束"); }
        if (!in(imed, "serving")) die("z-imed 沒有好");
        for (int m = 0; m < kM; ++m) {
            now = 1 + m % 3; lang[now] = m; focus(); settle(6); const size_t was = outp[now].size(); while (nextid % 3 != 1) ++nextid; for (int i = 0; i < 6; ++i) press(); if (in(comp, "picking")) press(); press(true);
            if (m && !in(comp, "empty")) die("打完沒有回到空的"); if (outp[now].size() - was != (m ? 3u : 6u)) die("字數不對");
        }
        // 注音打到一半換格：已成字的留在原本那格
        now = 1; lang[1] = 1; lang[2] = 0; focus(); settle(4); while (nextid % 3 != 0) ++nextid; const size_t was = outp[1].size(); press(); press(); if (!in(comp, "composing")) die("沒有在組字"); press(); now = 2; focus(); if (outp[1].size() != was + 1 || !in(comp, "direct")) die("換格時字不見了");
        now = 1; focus(); settle(2); if (!in(comp, "empty")) die("換回來不能打"); crash(1); settle(4); if (!in(comp, "empty")) die("輸入法重啟後不能打");
        press(); crash(0); const size_t w2 = outp[1].size(); press(); if (outp[1].size() != w2 + 1) die("z-imed 不在就不能打英文"); begin(); settle(3); if (!in(comp, "empty")) die("z-imed 重啟後不能打");
        goodtable = true; answered = false; const int a0 = added; imp = make("z-import-table", "匯入"); sweep(); settle(2); if (!in(imp, "previewing")) die("好的表看不懂"); answered = true; fire(imp, "answer.yes"); if (imp || added != a0 + 1) die("加不進去"); lang[1] = 3; focus(); settle(4); if (!in(comp, "empty")) die("匯入的不能用");
        // 每一種狀況照順序做一遍
        auto must = [&](bool ok, const char* why) { if (!ok) die(why); };
        now = 1; lang[1] = 2; focus(); settle(4); must(in(comp, "empty"), "大易不能用"); while (nextid % 3 != 0) ++nextid;
        press(); must(in(comp, "composing"), "沒有在組字"); half = 0; fire(comp, "text.cleared"); must(in(comp, "empty"), "按 Esc 沒有用");
        while (nextid % 3 != 2) ++nextid; press(); press(); must(in(comp, "picking"), "沒有列出來選"); fire(comp, "key.cancel"); must(in(comp, "composing"), "選字按 Esc 沒有用"); { size_t w = outp[1].size(); conv.push_back(half); half = ++nextid; typedin[half & 65535] = 1; fire(comp, "text.finished"); must(in(comp, "composing") && outp[1].size() == w + 1, "前半句送出後，後面的不見了"); half = 0; fire(comp, "text.cleared"); }
        fire(ime[2], "words.changed"); must(in(ime[2], "ready") && in(comp, "empty"), "存學到的詞以後不能打");
        badfile[2] = true; fire(ime[2], "file.changed"); must(in(eng[2], "failed"), "詞庫壞了卻不知道"); settle(1); for (int i = 0; i < 4 && !in(comp, "failed"); ++i) tick(comp.get()); must(in(comp, "failed"), "壞的輸入法還在等"); { size_t w = outp[1].size(); press(); must(outp[1].size() == w + 1, "輸入法壞了，連英文都打不了"); }
        lang[1] = 1; focus(); settle(2); must(in(comp, "empty"), "一種壞了，別種也不能用"); lang[1] = 2; focus(); settle(1); must(in(comp, "failed"), "壞的又要用，沒有說不行"); badfile[2] = false; fire(ime[2], "file.changed"); settle(2); must(in(eng[2], "ready") && in(comp, "empty"), "換了好的詞庫還是不能用");
        fire(eng[1], "engine.unused"); must(in(eng[1], "off") && !ime[1], "沒人用還占著"); fire(eng[3], "engine.removed"); must(in(eng[3], "off"), "移除不掉"); lang[1] = 1; focus(); settle(2); must(in(comp, "empty"), "再用時載不回來");
        auto start = [&] { goodtable = true; answered = false; imp = make("z-import-table", "匯入"); sweep(); }; const int a1 = added;
        start(); settle(1); crash(4); must(!imp && added == a1, "試打當掉的表沒有拒絕"); goodtable = false; answered = false; imp = make("z-import-table", "匯入"); sweep(); must(!imp && added == a1, "壞的表沒有拒絕");
        crash(5); must(in(comp, "away"), "z-win 當掉還在等字"); winup = true; now = 1; post(imed, "peer.up.z-win"); sweep(); must(!in(comp, "away"), "z-win 回來後沒有接上");
        fire(imed, "peer.down.z-win"); winup = false; now = 0; fire(imed, "win.focus"); if (!in(comp, "away")) die("z-win 不在還在等字");
    }
    for (auto& e : expected) if (!seen.count(e)) printf("  沒走到 %s\n", e.c_str());
    printf("輸入法 %d 輪，都對得上；%ld 個字、當掉 %ld 次\n", kRounds, total[0], total[1]);
}
