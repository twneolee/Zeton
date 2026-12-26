// 記憶體（P8b）：z-memd、每個檔案一份 z-mapping、z-memcheck，z-init 那邊每支停住的程式一份 z-paging，和真的 z-fsd、z-disk、z-volume 放在一起跑。
// 三支程式：0 當成 z-npud（大模型，記憶體不夠會先放），1、2 是一般程式。隨機當掉、拔換磁碟、磁碟重設、記憶體壞、z-init 換人、漏掉 event。
// 隨時檢查：不會給超過、還有人用的檔案不會放掉、載進來的是對的檔案；安靜下來後沒有程式停著、當掉的沒有拿著記憶體、夠用時模型回得來。
#include <zeton/scxml/arena.h>
#include <zeton/scxml/chart.h>
#include <algorithm>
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

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 7);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen, expected;
std::vector<string> story;
bool calm, smooth;

constexpr int kTotal = 40, kProg = 3, kSize[3] = {12, 4, 4};   // 一格 2 MB
struct Wait { int prog, ticket, block; };
struct Box { string name, file; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> todo; bool due = false; int id = 0, tries = 0; bool wrong = false; std::vector<Wait> wait; string bye; };
struct Map { int file, media, gen, epoch; std::set<int> have; std::set<std::pair<int, int>> users; bool all; bool lost = false; };   // 帳本：在服務外面
std::map<int, Map> book; std::map<std::pair<int, int>, int> heap; int bad, hold, nextmap;
std::map<int, std::unique_ptr<Box>> maps; std::unique_ptr<Box> memd, check, page[kProg], fsd, disk, vol;
int gen[kProg], uses[kProg], ticket, stuck[kProg], stuckmap[kProg], stucktick[kProg]; bool npurest, gone, told; std::set<int> pending; int testleft, suspect; bool evictwait;
int media, medias, fsdgen, epoch, disk0, version; bool busy;   // 現在插著哪一支（0 = 沒有）、磁碟在重設
long total[8];
struct Mail { string to, ev; int a = 0, b = 0, c = 0; };
std::map<string, std::deque<Mail>> ring;                     // 送的那邊 → 先進先出

string where(Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
int used() { int n = bad + hold; for (auto& [k, v] : heap) n += v; for (auto& [k, m] : book) n += m.have.size(); return n; }
int left() { return kTotal - used(); }
std::vector<Box*> all() { std::vector<Box*> v; for (Box* b : {memd.get(), check.get(), fsd.get(), disk.get(), vol.get(), page[0].get(), page[1].get(), page[2].get()}) if (b && b->c) v.push_back(b); for (auto& [k, b] : maps) if (b->c) v.push_back(b.get()); return v; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str());
    for (size_t i = story.size() > 60 ? story.size() - 60 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : all()) printf("  [%s]%s\n", b->name.c_str(), where(*b).c_str());
    printf("  剩 %d 格，壞 %d，插著 %d\n", left(), bad, media); exit(1);
}
bool in(const std::unique_ptr<Box>& b, const char* s) { return b && b->c && b->c->is(s); }
void act(Box& b, const string& s);
void out(Box& b, const string& e, const string& t);
void level();
void pump(Box& b) { for (int n = 0; b.c && !b.todo.empty(); ++n) { if (n > 300) die(b.name + " 停不下來"); string e = b.todo.front(); b.todo.pop_front(); story.push_back("  " + b.name + " : " + e); b.c->send(e.c_str()); } }
void post(Box* b, const string& e) { if (b && b->c) b->todo.push_back(e); }
void sweep();
void fire(Box* b, const string& e) { if (!b || !b->c) return; story.push_back(b->name + " <- " + e); b->c->send(e.c_str()); sweep(); }
void start(Box& b, const string& file) {
    b.file = file; b.todo.clear(); b.due = false;
    if (!texts.count(file)) { std::ifstream f(dir + "/next/" + file + ".scxml"); if (!f) f.open(dir + "/" + file + ".scxml"); std::stringstream s; s << f.rdbuf(); texts[file] = s.str(); }
    constexpr size_t kMem = 64 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8);
    new (&b.arena) Arena(reinterpret_cast<uint8_t*>(b.mem.get()), kMem);
    b.c = new (b.arena.alloc(sizeof(Chart), alignof(Chart))) Chart();
    Hooks h; h.ctx = &b;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; b.due = false; seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); act(b, s); };
    h.send = [](void* p, int, const char* e, const char* t) { out(*static_cast<Box*>(p), e, t); };
    const char* err = nullptr; const string& s = texts[file];
    if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(file + "." + b.c->state_id(k));
    b.c->start();
}
std::unique_ptr<Box> make(const string& file, const string& name, int id = 0) { auto b = std::make_unique<Box>(); b->name = name; b->id = id; return b; }
void run(std::unique_ptr<Box>& slot, const string& file, const string& name, int id = 0) { slot = make(file, name, id); start(*slot, file); }
bool bad1(unsigned n) { return !calm && !smooth && !rnd(n); }
void mail(const string& from, Mail m) { if (calm || smooth || rnd(12)) ring[from].push_back(m); }

int missing(const Map& m) { for (int k = 1; k <= kSize[m.file]; ++k) if (!m.have.count(k)) return k; return 0; }
bool unused(const Map& m) { return m.users.empty(); }
const char* lvl() { const int f = left() * 100 / kTotal; return f < 5 ? "memory.critical" : f < (told ? 20 : 15) ? "memory.low" : "memory.plenty"; }
void spare(int need) { if (hold && left() < need) { hold = 0; if (in(check, "testing")) { check->due = false; post(check.get(), "memory.wanted"); } } }   // 正在測的馬上讓出來
void level() {   // 帳有變：跨過線才送
    if (left() < 0) die("給超過了");
    if (left() > 0) for (auto& [k, b] : maps) if (b->c && b->c->is("starved")) post(b.get(), "memory.freed");
    if (!memd || !memd->c) return;
    const string l = lvl();
    if (in(memd, "plenty") && l != "memory.plenty") post(memd.get(), l);
    if ((in(memd, "tight") && l != "memory.low") || ((in(memd, "critical") || in(memd, "asking")) && l != "memory.critical")) post(memd.get(), l);
}
void grant(int p) {
    if (!memd || !memd->c || in(memd, "restoring") || in(memd, "broken") || in(memd, "rebuilding")) return;
    const int n = 1 + rnd(4); spare(n + 2); if (left() - n < 2) { ++total[0]; return; }
    heap[{p, gen[p]}] += n; level();
}
void giveback(int p) { auto it = heap.find({p, gen[p]}); if (it == heap.end()) return; if (rnd(2)) heap.erase(it); else if (--it->second == 0) heap.erase(it); level(); }
bool readable() { return fsd && fsd->c && in(vol, "mounted") && in(disk, "serving") && disk0 == media && media && !busy; }
void map(int p, int f, bool whole) {
    if (in(disk, "serving") && !busy && disk0 != media) fire(disk.get(), "error.absent");   // 開檔時才發現換過
    if (!memd || !memd->c || !in(memd, "serving") || uses[p] || !readable()) return;
    int id = 0; for (auto& [k, m] : book) if (m.file == f && m.media == media * 10 + version && !m.lost) id = k;
    if (whole) {   // 整份要放得下才答應，不然載進來又馬上被請出去
        int can = left() + hold - kSize[f]; if (id) can += book[id].have.size(); for (auto& [k, m] : book) if (k != id && unused(m)) can += m.have.size();
        if (can * 100 / kTotal < 20) { ++total[1]; return; }
    }
    if (!id) { id = ++nextmap; book[id] = Map{f, media * 10 + version, fsdgen, epoch, {}, {}, whole}; maps[id] = make("z-mapping", "檔案" + std::to_string(id), id); book[id].users.insert({p, gen[p]}); uses[p] = id; start(*maps[id], "z-mapping"); }
    else { book[id].users.insert({p, gen[p]}); uses[p] = id; if (whole) { book[id].all = true; if (in(maps[id], "ready") && missing(book[id])) post(maps[id].get(), "block.pending"); } }
    if (p == 0) npurest = false;
}
void unmap(int p) { if (!uses[p]) return; if (memd && memd->c && book.count(uses[p])) book[uses[p]].users.erase({p, gen[p]}); uses[p] = 0; level(); }
void crash(int p) {   // 程式當掉、重啟
    story.push_back("程式" + std::to_string(p) + " 當掉"); if (page[p]) page[p].reset(); stuck[p] = 0; uses[p] = 0; if (p == 0) npurest = true; const int g = gen[p]++;
    pending.insert(p); (void)g; if (memd && memd->c) post(memd.get(), "peer.down.prog" + std::to_string(p));
}
void touch(int p) {
    if (stuck[p] || !uses[p] || !book.count(uses[p])) return;
    const int b = 1 + rnd(kSize[book[uses[p]].file]); if (book[uses[p]].have.count(b)) return;
    if (p == 0 && smooth) ++total[2];
    stuck[p] = b; stuckmap[p] = uses[p]; stucktick[p] = ++ticket; ++total[3]; run(page[p], "z-paging", "等載入" + std::to_string(p), p);
}
void dead_memd() { story.push_back("z-memd 當掉"); memd.reset(); check.reset(); maps.clear(); hold = 0; }
void kill_users() { for (int p = 0; p < kProg; ++p) if (uses[p] || heap.count({p, gen[p]})) crash(p); }

void out(Box& b, const string& e, const string& t) {
    if (t == "#_users") { told = e == "memd.tight" ? true : false; mail("memd", {"prog", e}); return; }
    if (t == "#_waiters") {
        const Map& m = book[b.id]; std::vector<Wait> keep;
        for (auto& w : b.wait) { const bool have = m.have.count(w.block); if (e == "mapping.loaded" ? have : !have) mail("memd", {"page", e, w.prog, w.ticket}); else keep.push_back(w); }
        b.wait = keep; return;
    }
    if (t == "#z-memd") { mail("init", {"map", e, stuckmap[b.id], stuck[b.id], stucktick[b.id]}); ring["init"].empty() ? void() : void(ring["init"].back().to = "map" + std::to_string(b.id)); return; }
    if (t == "#_peer") { mail("disk", {"driver", e}); return; }
    if (b.file == "z-mapping") { post(memd.get(), e); if (e == "mapping.released") { if (!unused(book[b.id])) die("還有人在用就放掉了"); book.erase(b.id); b.bye = "收掉"; level(); } return; }
    if (b.file == "z-volume") post(fsd.get(), e);
}
void act(Box& b, const string& s) {
    auto say = [&](const string& e) { b.todo.push_back(e); };
    const string& f = b.file;
    if (f == "z-memd") {
        if (s == "restoring") { if (bad1(12)) say("error.ledger"); else { for (auto& [k, m] : book) { m.lost = false; maps[k] = make("z-mapping", "檔案" + std::to_string(k), k); start(*maps[k], "z-mapping"); } for (auto& [k, v] : heap) if (k.second != gen[k.first]) pending.insert(k.first); for (auto& [k, m] : book) for (auto& u : m.users) if (u.second != gen[u.first]) pending.insert(u.first); say("done"); } }
        if (s == "rebuilding") { heap.clear(); book.clear(); maps.clear(); pending.clear(); for (int p = 0; p < kProg; ++p) uses[p] = 0; b.bye = "重開"; say(bad1(6) ? "error.memory" : "done"); }
        if (s == "measuring") say(!pending.empty() ? "reclaim.pending" : lvl());
        if (s == "plenty") { told = false; if (string(lvl()) != "memory.plenty") say(lvl()); }
        if (s == "tight") { told = true; if (string(lvl()) != "memory.low") say(lvl()); }
        if (s == "critical" || s == "asking") { told = true; if (s == "asking") ++total[4]; if (string(lvl()) != "memory.critical") say(lvl()); }
        if (s == "evicting") { evictwait = false; for (auto& [k, m] : book) if (unused(m)) { evictwait = true; post(maps[k].get(), "mapping.evict"); } if (!calm && !rnd(6)) for (auto& [k, m] : book) if (unused(m) && !m.lost) for (int p = 1; p < kProg; ++p) if (!uses[p] && !stuck[p]) { m.users.insert({p, gen[p]}); uses[p] = k; break; }   // 剛說要放，就有人來要
            if (!evictwait) say(lvl()); }
        if (s == "collecting") b.due = true;
        return;
    }
    if (f == "z-mapping") {
        Map& m = book[b.id];
        if (s == "ready") { bool w = false; for (auto& x : b.wait) w |= !m.have.count(x.block); if (!missing(m)) say("file.complete"); else if (w || m.all) say("block.pending"); }
        if (s == "loading" || s == "starved") b.due = s == "loading";
        if (s == "reopening") b.due = true;
        if (s == "retrying" && ++b.tries > 30) { b.tries = 0; say("limit"); }
        if (s == "lost") m.lost = true;
        if (s == "checking") { bool p = false; for (auto& x : b.wait) p |= m.have.count(x.block) > 0; say(p ? "block.present" : "block.missing"); }
        if (s == "answering") say("done");
        if (s == "releasing") say(unused(m) ? "done" : "file.used");
        return;
    }
    if (f == "z-memcheck") {
        if (s == "resting" && (testleft || suspect)) say("test.pending");
        if (s == "testing") { if (!testleft && !suspect) say("test.finished"); else if (left() < 3) say("memory.wanted"); else { hold = 1; b.due = true; } } else hold = 0;
        if (s == "auditing" || s == "reporting" || s == "marking") b.due = true;
        return;
    }
    if (f == "z-paging") {
        if (s == "asking") { if (gone) say("error.gone"); else if (++b.tries > 24) { if (calm) die("一直沒有人回答"); say("limit"); } }
        if (s == "resuming") { stuck[b.id] = 0; say("done"); }
        if (s == "failing") { ++total[5]; if (smooth) die("什麼都沒出錯卻讀不到"); b.bye = "當掉"; say("done"); }
        if (s == "end" && b.bye.empty()) b.bye = "收掉";
        return;
    }
    if (f == "z-disk") { if (s == "scanning" || s == "verifying") b.due = true; if (s == "attached") post(vol.get(), "volume.found"); if (s == "waiting" || s == "absent" || s == "unusable") post(vol.get(), "volume.gone"); }
    if (f == "z-volume") { if (s == "checking") say("done"); if (s == "mounted") ++epoch; }
}
void sweep() {   // 做完手上的，收掉結束的
    for (int n = 0;; ++n) {
        if (n > 2000) die("停不下來"); bool more = false;
        for (Box* b : all()) if (!b->todo.empty()) { pump(*b); more = true; break; }
        if (more) continue;
        for (auto it = maps.begin(); it != maps.end();) if (!it->second->bye.empty()) { it = maps.erase(it); more = true; } else ++it;
        if (memd && memd->bye == "重開") { memd->bye.clear(); for (int p = 0; p < kProg; ++p) crash(p); more = true; }
        for (int p = 0; p < kProg; ++p) if (page[p] && page[p]->c->is("end")) { const bool dead = page[p]->bye == "當掉"; page[p].reset(); more = true; if (dead) crash(p); }
        if (in(memd, "evicting") && evictwait) { bool w = false; for (auto& [k, m] : book) w |= unused(m) && !(maps.count(k) && (maps[k]->c->is("checking") || maps[k]->c->is("answering"))); if (!w) { evictwait = false; post(memd.get(), lvl()); more = true; } }
        if (!more) return;
    }
}
void work(Box& b) {   // 要等一下才有結果的動作
    if (!b.due) return; b.due = false; const string& f = b.file;
    if (f == "z-memd") { for (int p : pending) { std::erase_if(heap, [&](auto& h) { return h.first.first == p && h.first.second != gen[p]; }); for (auto& [k, m] : book) std::erase_if(m.users, [&](auto& u) { return u.first == p && u.second != gen[p]; }); } pending.clear(); level(); fire(&b, "done"); return; }
    if (f == "z-mapping" && b.c->is("loading")) {
        Map& m = book[b.id]; int k = 0; for (auto& w : b.wait) if (!m.have.count(w.block)) { k = w.block; break; }
        if (!k && m.all) k = missing(m);
        if (!k) { fire(&b, "done"); return; }
        spare(1); if (left() < 1) { fire(&b, "error.memory"); return; }
        if (!fsd || !fsd->c || (m.gen != fsdgen && !b.wrong)) { fire(&b, "error.closed"); return; }
        if ((m.epoch != epoch && !b.wrong) || in(vol, "absent")) { fire(&b, "error.gone"); return; }
        if (in(disk, "serving") && disk0 != media) fire(disk.get(), "error.absent");
        if (busy || !readable()) { b.due = true; return; }
        if (bad1(60)) { fire(&b, "error.read"); return; }
        if (b.wrong || m.media / 10 != media) die("載到別支隨身碟的檔案"); b.tries = 0;
        m.have.insert(k); level(); fire(&b, "done"); return;
    }
    if (f == "z-mapping") { Map& m = book[b.id]; if (in(disk, "serving") && !busy && disk0 != media) fire(disk.get(), "error.absent"); if (!readable()) { fire(&b, "error.absent"); return; } if (m.media != media * 10 + version) { b.wrong = true; fire(&b, "error.changed"); return; } m.gen = fsdgen; m.epoch = epoch; /* 核對過才寫進帳本 */ fire(&b, "done"); return; }
    if (f == "z-memcheck") {
        if (b.c->is("testing")) { const bool err = bad < 3 && bad1(15); const bool sus = suspect; suspect = 0; if (!sus) --testleft; if (testleft < 0) testleft = 0; fire(&b, err ? "error.bits" : "block.good"); return; }
        if (b.c->is("marking")) { hold = 0; if (left() > 0) ++bad; else if (!book.empty()) { } level(); fire(&b, bad1(3) ? "error.write" : "done"); return; }
        fire(&b, b.c->is("auditing") && bad1(6) ? "audit.mismatch" : "done"); return;
    }
    if (f == "z-disk") { if (!media || busy) { fire(&b, "error.absent"); return; } if (b.c->is("scanning")) { disk0 = media; fire(&b, "done"); } else fire(&b, disk0 == media ? "done" : "error.changed"); }
}
void deliver(const string& from) {
    auto& q = ring[from]; if (q.empty()) return; Mail m = q.front(); q.pop_front();
    if (m.to == "prog") {   // 三支都收得到；只有 z-npud 會照做
        if (m.ev == "memd.tight") { if (uses[0] && !stuck[0]) { unmap(0); npurest = true; } else if (!stuck[0]) giveback(0); if (calm) for (int p = 1; p < kProg; ++p) giveback(p); }
        else if (npurest && !stuck[0]) map(0, 0, true);
        sweep(); return;
    }
    if (m.to == "page") { if (page[m.a] && stuck[m.a] && stucktick[m.a] == m.b) fire(page[m.a].get(), m.ev); return; }
    if (m.to.rfind("map", 0) == 0) { auto it = maps.find(m.a); if (it == maps.end() || !it->second->c) return; auto& w = it->second->wait; if (std::none_of(w.begin(), w.end(), [&](auto& x) { return x.ticket == m.c; })) w.push_back({m.to[3] - '0', m.c, m.b}); fire(it->second.get(), m.ev); return; }
    if (m.to == "query") { fire(memd.get(), "mem.query"); return; }
    if (m.to == "driver") { mail("driver", {"disk", media && !busy ? "disk.ready" : busy ? "disk.lost" : "disk.none"}); return; }
    fire(disk.get(), m.ev);
}
void timeout(Box* b) { if (smooth && (b->c->is("starved") || b->c->is("reopening"))) return; if (b->file == "z-memcheck" && b->c->is("testing")) fire(b, "audit.due"); else fire(b, "timeout"); }
void startfsd() { ++fsdgen; run(vol, "z-volume", "分區"); run(fsd, "z-fsd", "z-fsd"); run(disk, "z-disk", "磁碟"); sweep(); }
void startmemd() { run(memd, "z-memd", "z-memd"); run(check, "z-memcheck", "檢查"); sweep(); for (auto& p : page) if (p) fire(p.get(), "peer.up.z-memd"); }

int main(int, char** argv) {
    dir = argv[1]; const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 20000; int back = 0, smooths = 0;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); calm = false; smooth = !rnd(5); ring.clear(); book.clear(); heap.clear(); maps.clear(); memd.reset(); check.reset(); for (auto& p : page) p.reset(); pending.clear();
        bad = hold = nextmap = ticket = testleft = suspect = epoch = fsdgen = version = 0; busy = gone = told = false; media = medias = 1; npurest = true;
        for (int p = 0; p < kProg; ++p) gen[p] = 1, uses[p] = stuck[p] = 0;
        startfsd(); startmemd(); smooths += smooth;
        auto some = [&] { std::vector<string> v; for (auto& [k, q] : ring) if (!q.empty()) v.push_back(k); if (!v.empty()) deliver(v[rnd(v.size())]); };
        auto step = [&] { auto v = all(); std::vector<Box*> d; for (Box* b : v) if (b->due) d.push_back(b); if (!d.empty()) work(*d[rnd(d.size())]); sweep(); };
        for (int n = 0, k = rnd(300); n < k; ++n) {
            const int p = rnd(kProg);
            switch (rnd(26)) {
                case 0: case 1: if (!stuck[p]) grant(p); break;
                case 2: if (!stuck[p]) giveback(p); break;
                case 3: if (!stuck[p] && p) map(p, rnd(3), false); break;
                case 4: if (!stuck[p] && p && uses[p]) unmap(p); break;
                case 5: case 6: case 7: touch(p); break;
                case 8: { auto v = all(); if (!v.empty()) timeout(v[rnd(v.size())]); } break;
                case 9: if (npurest) mail("prog", {"query", "mem.query"}); break;
                case 10: if (!smooth && !rnd(4)) crash(p); break;
                case 11: if (!smooth && !rnd(8) && memd) { dead_memd(); if (!rnd(25)) { gone = true; story.push_back("z-memd 被放棄"); } } else if (!memd && !gone) startmemd(); break;
                case 12: if (!smooth && !rnd(8)) { story.push_back("z-fsd 當掉"); fsd.reset(); disk.reset(); vol.reset(); for (auto& [k2, b] : maps) post(b.get(), "peer.down.z-fsd"); sweep(); } break;
                case 13: if (!fsd) startfsd(); break;
                case 14: if (!smooth && !rnd(6)) { story.push_back("拔掉或換一支"); media = media && rnd(2) ? 0 : rnd(3) ? ++medias : 1; mail("driver", {"disk", "disk.gone"}); if (media) mail("driver", {"disk", "disk.ready"}); } break;
                case 15: if (!smooth && !rnd(4)) { busy = !busy; mail("driver", {"disk", busy ? "disk.lost" : "disk.ready"}); } break;
                case 16: if (!rnd(6)) { testleft = 3; fire(check.get(), rnd(5) ? "cmd.memtest" : "cmd.memtest_off"); } break;
                case 17: if (!smooth && !rnd(6)) { suspect = 1; fire(check.get(), "service.suspect"); } break;
                case 18: if (!smooth && !rnd(8)) { story.push_back("z-init 換人"); for (int i = 0; i < kProg; ++i) if (page[i]) run(page[i], "z-paging", "等載入" + std::to_string(i), i); } break;
                case 19: if (!smooth && !rnd(8) && !book.empty()) { auto it = std::next(book.begin(), rnd(book.size())); if (!it->second.have.empty() && bad < 3) { it->second.have.erase(it->second.have.begin()); ++bad; if (maps.count(it->first)) post(maps[it->first].get(), "block.bad"); } } break;
                case 20: if (!rnd(10)) ++version; break;   // 模型換版
                case 21: case 22: step(); break;
                default: some();
            }
            sweep(); if (left() < 0) die("給超過了");
            for (int i = 0; i < kProg; ++i) if (!!page[i] != !!stuck[i]) die("停著卻沒有人管");
        }
        calm = true; busy = false; for (auto& p : page) if (p) p->tries = 0; if (!media) media = ++medias; if (!fsd) startfsd(); if (!memd && !gone) startmemd(); if (in(memd, "broken")) { dead_memd(); startmemd(); }
        for (int k = 0; k < 40; ++k) {
            for (int n = 0; n < 60; ++n) { some(); step(); }
            for (Box* b : all()) { bool live = false; for (Box* x : all()) live |= x == b; if (live) timeout(b); }
            if (npurest) mail("prog", {"query", "mem.query"});
        }
        for (int n = 0; n < 200; ++n) { some(); step(); }
        for (int p = 0; p < kProg; ++p) if (stuck[p]) die("還有程式停著");
        if (gone) continue;
        for (auto& [k, v] : heap) if (k.second != gen[k.first]) die("當掉的還拿著記憶體");
        for (auto& [k, m] : book) for (auto& u : m.users) if (u.second != gen[u.first]) die("當掉的還占著檔案");
        if (book.size() != maps.size()) die("檔案和圖的數量不一樣");
        if (!in(memd, "plenty")) die("還完了卻沒有回到夠用");
        if (testleft && !in(check, "testing") && !in(check, "yielding")) die("記憶體測一半停住");
        int other = 0; for (auto& [k, v] : heap) other += v; for (auto& [k, m] : book) if (!unused(m)) other += m.have.size();
        if (npurest && other + bad + kSize[0] <= kTotal * 7 / 10) die("夠用了，大模型卻沒有回來");
        back += !npurest;
    }
    for (auto& e : expected) if (!seen.count(e)) printf("  沒走到 %s\n", e.c_str());
    printf("記憶體 %d 輪，都對得上；停下來載入 %ld 次、讀不到 %ld 次；不答應 %ld 次、問要關哪支 %ld 次；最後模型在用的 %d 輪\n", kRounds, total[3], total[5], total[0], total[4], back);
}
