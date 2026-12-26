// 關機、重開機（P12b）：z-power 和每支服務一份 z-service（z-init 跑的）、next/ 的 z-fsd、兩個分區各一份 z-volume、z-desk。
// 六支服務：0 命令列、1 網路、2 z-desk（登入後才有）；最後才停的：3 畫面、4 z-fsd、5 磁碟驅動。
// 隨機：任何時候服務當掉、z-init 換人、寫不進去、檔案還開著、人說不關了、取消、漏掉 event、關不了電源。
// 隨時檢查：還沒存就不會開始停；一開始停就不會回頭；磁碟沒卸載好不會停磁碟驅動（除非等太久，要有紀錄）；斷電時該停的都停了。
// 最後：一定關得掉；沒有故意弄壞時每個分區都是乾淨的；取消以後每支服務都還在。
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

std::mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 6);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
std::map<string, string> texts;
std::set<string> seen, expected;
std::vector<string> story;
bool calm, smooth;
struct Box { string name, file; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> todo; bool fresh = false; int id = 0; };
using P = std::unique_ptr<Box>;
constexpr int kN = 6; const char* kName[kN] = {"服務 命令列", "服務 網路", "服務 z-desk", "服務 z-gfx", "服務 z-fsd", "服務 z-blkd"};
P power, svc[kN], fsd, vol[2], desk;
string table[kN], step;                 // 服務表：在 z-init 外面
bool dirty[2], opened[2], wbad;         // 分區掛上就算髒，卸載好才乾淨；檔案還開著；寫不進去
bool unsaved, asking, forced, lost, cut, halted, nopower; int tries, faults[kN]; long total[6]; bool cancelled;

bool in(const P& b, const char* s) { return b && b->c && b->c->is(s); }
string where(const Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
std::vector<Box*> all() { std::vector<Box*> v; if (power) v.push_back(power.get()); for (auto& s : svc) if (s) v.push_back(s.get()); for (P* p : {&fsd, &vol[0], &vol[1], &desk}) if (*p) v.push_back(p->get()); return v; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str()); for (size_t i = story.size() > 60 ? story.size() - 60 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (Box* b : all()) printf("  [%s]%s\n", b->name.c_str(), where(*b).c_str()); printf("  紀錄 %s 髒 %d %d 沒存 %d\n", step.c_str(), dirty[0], dirty[1], unsaved); exit(1);
}
void post(const P& b, const string& e) { if (b) b->todo.push_back(e); }
void lossy(const P& b, const string& e) { if (calm || smooth || rnd(10)) post(b, e); }
bool late() { return in(power, "parking") || in(power, "powering") || in(power, "halted"); }
bool wants(int k) { return k < 3 || late(); }
bool stopped(int k) { return !svc[k] || in(svc[k], "off") || in(svc[k], "gave_up"); }
void out(void* x, int, const char* e, const char* t) {
    Box& b = *static_cast<Box*>(x); const string to = t, ev = e;
    if (to == "#_services") { for (int k = 0; k < kN; ++k) if (wants(k)) post(svc[k], ev); return; }
    if (to == "#z-fsd") return lossy(fsd, ev); if (to == "#z-desk") return lossy(desk, ev);
    if (to == "#_parent" && b.file == "z-volume") return post(fsd, ev);
    if (to == "#z-init" && ev != "desk.power") return lossy(power, ev);
    if (to == "#_terminal") return lossy(desk, "term.ready");
    if (to == "#z-appd" && ev == "desk.quit") { asking = unsaved; if (!unsaved) lossy(desk, "appd.none"); }
    if (to == "#z-appd" && ev == "desk.stay") asking = false;
}
P make(const string& file, const string& name, int id = 0) {
    P p = std::make_unique<Box>(); Box& b = *p; b.file = file; b.name = name; b.id = id;
    string& s = texts[file]; if (s.empty()) { std::ifstream f(dir + "/next/" + file + ".scxml"); if (!f) f.open(dir + "/" + file + ".scxml"); std::stringstream q; q << f.rdbuf(); s = q.str(); }
    constexpr size_t kMem = 64 * 1024; b.mem = std::make_unique<uint64_t[]>(kMem / 8); b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), kMem, 0}; b.c = Chart::create(b.arena);
    Hooks h; h.ctx = &b; h.send = out;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); if (!s) return; b.fresh = true; seen.insert(b.file + "." + s); story.push_back("  " + b.name + " 進 " + s); };
    const char* err = nullptr; if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) die(file + "：" + (err ? err : "讀不懂"));
    if (file == "z-power" || file == "z-fsd") for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(file + "." + b.c->state_id(k));
    b.c->start(); return p;
}
bool bad(unsigned n) { return !calm && !smooth && !rnd(n); }
void leave(int k) {      // 這支服務的程式不在了
    if (k == 4) { fsd.reset(); vol[0].reset(); vol[1].reset(); }
    if (k == 5) for (auto& v : vol) post(v, "volume.gone");
    if (k == 2 && desk) { desk.reset(); asking = false; }
    if (k < 2) opened[k] = false;
}
void act(Box& b) {
    b.fresh = false; auto say = [&](const char* e) { b.todo.push_back(e); }; auto is = [&](const char* s) { return b.c->is(s); };
    if (b.file == "z-power") {
        if (is("adopt")) say(step.empty() ? "power.none" : step.c_str());
        if (is("idle") || is("asking") || is("checking")) { if (!step.empty()) die("開始停了又回頭"); if (is("idle")) tries = 0; }
        if (is("checking")) { ++total[0]; say(bad(8) ? "error.busy" : "done"); }
        if (is("asking") && stopped(2)) say("users.none");
        if (is("stopping")) { if (step.empty() && unsaved && !stopped(2)) die("還沒存就開始停"); if (step != "power.stopping") { step = "power.stopping"; tries = 0; } bool ok = true; for (int k = 0; k < 3; ++k) ok &= stopped(k); if (ok) say("services.stopped"); }
        if (is("unmounting")) { if (step != "power.unmounting") { step = "power.unmounting"; tries = 0; } if (stopped(4)) say("error.absent"); }
        if (is("parking")) { if (step != "power.parking") { step = "power.parking"; tries = 0; } for (int k = 0; k < 2; ++k) if (dirty[k] && fsd && !forced && in(vol[k], "mounted")) die("還沒卸載就停磁碟"); bool ok = true; for (int k = 0; k < kN; ++k) ok &= stopped(k); if (ok) say("services.stopped"); }
        if (is("powering")) { for (int k = 0; k < kN; ++k) if (!stopped(k) && !forced) die("還有服務在跑就關電源"); if (nopower) say("error.unsupported"); else { cut = true; ++total[1]; } }
        if (is("halted")) { halted = true; ++total[2]; } return;
    }
    if (b.file == "z-service") {
        const int k = b.id;
        if (is("adopt")) say(table[k].empty() ? "table.new" : table[k] == "off" ? "table.off" : table[k] == "gave_up" ? "table.gave_up" : table[k] == "running" ? "table.running" : "table.suspect");
        if (is("quarantined")) say("backup.ready"); if (is("waiting")) say("deps.ready");
        if (is("starting")) { table[k] = "starting"; say(bad(9) ? "error.start" : "ready"); }
        if (is("running") && table[k] != "running") { table[k] = "running"; if (k == 4) { fsd = make("z-fsd", "z-fsd"); for (int i = 0; i < 2; ++i) vol[i] = make("z-volume", "分區" + std::to_string(i), i); } if (k == 5 || k == 4) if (table[5] == "running") for (auto& v : vol) post(v, "volume.found"); if (k == 2) desk = make("z-desk", "z-desk"); }
        if (is("inspecting")) { leave(k); say("timeout"); }
        if (is("stopping")) { table[k] = "stopping"; leave(k); say(++faults[k] > 3 && !calm ? "limit" : "done"); }
        if (is("retiring")) { table[k] = "stopping"; leave(k); if (bad(12)) say("error.busy"); else say("done"); }
        if (is("off")) table[k] = "off"; if (is("gave_up")) table[k] = "gave_up"; return;
    }
    if (b.file == "z-fsd") {
        if (is("closing")) { bool any = false; for (auto& v : vol) if (in(v, "mounted") || in(v, "checking") || in(v, "repairing") || in(v, "unmounting")) { any = true; if (in(v, "mounted")) post(v, "cmd.umount"); } if (!any) say("volumes.clean"); } return;
    }
    if (b.file == "z-volume") {
        if (is("checking")) say(dirty[b.id] ? "volume.dirty" : "done"); if (is("repairing")) say("done"); if (is("mounted")) dirty[b.id] = true;
        if (is("unmounting")) { if (opened[b.id] || wbad) say(wbad ? "error.write" : "timeout"); else { dirty[b.id] = false; say("done"); } }
        return;
    }
    if (is("loading")) say("done"); if (is("end")) { post(svc[2], "cmd.stop"); }
}
void sweep() {
    for (int n = 0;; ++n) {
        if (n > 3000) die("停不下來"); bool more = false; if (cut) return;
        for (Box* b : all()) if (b->fresh) { act(*b); more = true; break; } else if (!b->todo.empty()) {
            string e = b->todo.front(); b->todo.pop_front(); more = true; story.push_back("  " + b->name + " : " + e); b->c->send(e.c_str());
            if (b->file == "z-volume" || (b->file == "z-fsd" && e == "volume.lost")) if (in(fsd, "closing")) { bool any = false; for (auto& v : vol) any |= in(v, "mounted") || in(v, "checking") || in(v, "repairing") || in(v, "unmounting"); if (!any) post(fsd, "volumes.clean"); }
            break;
        }
        if (!more) return;
    }
}
void fire(const P& b, const string& e) { if (!b || cut) return; story.push_back(b->name + " <- " + e); b->c->send(e.c_str()); sweep(); }
void tick(Box* b) {
    const string f = b->file; if (cut) return;
    if (f == "z-power" && (in(power, "stopping") || in(power, "unmounting") || in(power, "parking"))) if (++tries > 8) { if (calm || smooth) die("都正常卻等到放棄"); story.push_back("等太久"); forced = true; tries = 0; fire(power, "limit"); return; }
    if (f == "z-power" && !(in(power, "asking") || in(power, "stopping") || in(power, "unmounting") || in(power, "parking") || in(power, "powering"))) return;
    if (f == "z-service") { if (b->c->is("retiring")) { b->todo.push_back("done"); sweep(); } return; } if (f == "z-volume") return; if (f == "z-fsd" && !b->c->is("closing")) return;
    story.push_back(b->name + " <- timeout"); b->c->send("timeout"); sweep();
}
void answer(bool keep) { if (!asking || !desk) return; asking = false; if (keep) lossy(desk, "appd.kept"); else { unsaved = false; lossy(desk, "appd.none"); } sweep(); }
void swap() { story.push_back("z-init 換人"); ++total[3]; power.reset(); for (auto& s : svc) s.reset(); for (int k = 0; k < kN; ++k) svc[k] = make("z-service", kName[k], k); power = make("z-power", "z-power"); sweep(); }
int main(int, char** argv) {
    dir = argv[1]; const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 10000; long clean = 0, dirtyend = 0;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); power.reset(); for (auto& s : svc) s.reset(); fsd.reset(); vol[0].reset(); vol[1].reset(); desk.reset();
        for (auto& t : table) t.clear(); step.clear(); dirty[0] = dirty[1] = opened[0] = opened[1] = wbad = unsaved = asking = forced = cut = halted = cancelled = calm = false; tries = 0; for (int& f : faults) f = 0; nopower = !rnd(4); smooth = !rnd(3);
        for (int k = 0; k < kN; ++k) svc[k] = make("z-service", kName[k], k); power = make("z-power", "z-power"); if (!rnd(3)) table[2] = "off", svc[2].reset(), svc[2] = make("z-service", kName[2], 2); sweep();
        auto random = [&](int m) { while (m-- && !cut) switch (rnd(13)) {
            case 0: if (step.empty() || rnd(4)) { if (desk) unsaved = rnd(2); } break;
            case 1: if (in(power, "idle")) fire(power, rnd(2) ? "cmd.power" : "win.power"); break;
            case 2: if (in(power, "asking") && !rnd(3)) { cancelled = true; fire(power, "cmd.cancel"); bool ok = true; for (auto& s : svc) ok &= !in(s, "retiring"); if (!ok || !in(power, "idle")) die("取消了還在關"); if (smooth && in(desk, "leaving")) die("取消了，桌面還在登出"); } break;
            case 3: { const bool k = rnd(2), was = asking && desk; answer(k); if (k && was && smooth && in(power, "asking")) die("說不關了還在關"); break; }
            case 4: if (!smooth && !rnd(3)) { const int k = rnd(kN); if (in(svc[k], "running")) fire(svc[k], "fault"); } break;
            case 5: if (!smooth && !rnd(8)) swap(); break;
            case 6: { const int k = rnd(2); opened[k] = in(svc[k], "running") && rnd(2); break; }     // 檔案只有在跑的服務開得了
            case 7: if (!smooth && !rnd(6)) wbad = !wbad; break;
            case 8: if (in(desk, "active") && !rnd(4)) fire(desk, "choice.logout"); break;
            case 9: for (int& f : faults) f = 0; break;
            default: { auto v = all(); tick(v[rnd(v.size())]); } } };
        random(rnd(120)); const bool rough = !smooth;
        if (!cut) { calm = true; wbad = false; tries = 0; if (in(power, "idle")) { for (int k = 0; k < kN; ++k) if (k != 2 && !in(svc[k], "running") && !in(svc[k], "gave_up")) die("沒有要關機，卻有服務停了"); fire(power, "cmd.power"); }
            for (int n = 0; n < 60 && !cut && !halted; ++n) { answer(false); std::vector<string> v; for (Box* b : all()) v.push_back(b->name); for (auto& s : v) for (Box* b : all()) if (b->name == s) { tick(b); break; } } }
        if (!cut && !halted) die("關不掉"); if (nopower != halted) die("停在不對的地方");
        for (int k = 0; k < 2; ++k) { if (dirty[k] && !rough) die("都正常卻沒有卸載乾淨"); (dirty[k] ? dirtyend : clean)++; }
    }
    for (auto& e : expected) if (!seen.count(e)) printf("  沒走到 %s\n", e.c_str());
    printf("關機 %d 輪，都對得上；要關 %ld 次、關掉 %ld、停在「可以關電源」 %ld、z-init 換人 %ld；分區乾淨 %ld、沒寫完 %ld\n", kRounds, total[0], total[1], total[2], total[3], clean, dirtyend);
}
