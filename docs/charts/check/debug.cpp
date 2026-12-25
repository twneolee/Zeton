// 除錯流程放在一起跑：z-init 照顧兩支服務（z-service），z-debugd 的四張圖（主圖、z-gdb、z-target 每支服務一份、z-mailbox）。
// z-init 和 z-debugd 之間各有一條通道，先後順序隨機；隨機當掉（服務、z-debugd）、時間到、動作失敗、GDB 和面板搶同一支服務。
// 最後 GDB 離開、面板拿掉停點，要檢查：每支服務都在跑、沒有人在看、序列埠回到文字模式。中途也檢查沒有「停著卻沒有人看」。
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

constexpr int kServices = 2;
struct Box {
    string file, src;
    int id = -1; // 照顧哪一支服務
    std::unique_ptr<uint64_t[]> mem;
    Arena arena;
    Chart* c = nullptr;
    std::deque<string> names;
};
std::mt19937 rng(11);
unsigned rnd(unsigned n) { return rng() % n; }
string dir;
Box service[kServices], target[kServices], dbg, gdb, box;
bool gdb_on = false, gdb_ending = false;
int gdb_id = 0, box_id = 0;            // 這個連線、這個命令選的是哪一支
bool watch_gdb[kServices], watch_panel[kServices];
bool keep_ring = false;                // 對照用：z-debugd 當掉時不清它留下的命令
struct Note { int id; string ev; };
std::deque<Note> to_dbg, to_init;      // 兩個程式之間的通道：先進先出
std::deque<std::pair<Box*, string>> inner; // z-debugd 裡面，圖和圖之間
std::vector<string> story;
std::set<string> seen;
bool calm = false;                     // 收尾階段：動作不再失敗

void fire(Box& b, const string& ev);
bool in(Box& b, const char* s) { return b.c && b.c->is(s); }
int watchers(int id) { return watch_gdb[id] + watch_panel[id]; }

void on_send(void* ctx, int, const char* ev, const char* to) {
    Box& b = *static_cast<Box*>(ctx);
    const string t = to, e = ev;
    if (t == "#z-debugd") { to_dbg.push_back({b.id, e}); return; }
    if (t == "#_fix" || t == "#z-taiji" || t == "#_terminal") return; // 新的 z-service 會送；這個流程裡沒有它們，screen_ai 才有
    if (t == "#_init") { to_init.push_back({b.id, e}); return; }
    if (t == "#_target") {
        const bool is_gdb = &b == &gdb;
        const int id = is_gdb ? gdb_id : box_id;
        bool* w = is_gdb ? watch_gdb : watch_panel;
        if (e == "watch.on") { if (w[id]) return; w[id] = true; }
        if (e == "watch.off") { if (!w[id]) return; w[id] = false; }
        inner.push_back({&target[id], e});
        return;
    }
    if (t == "#_watchers") { if (gdb_on && gdb_id == b.id) inner.push_back({&gdb, e}); return; }
    printf("不認得的對象 %s\n", to), exit(1);
}
void load(Box& b) {
    if (b.src.empty()) { std::ifstream f(dir + "/next/" + b.file + ".scxml"); if (!f) f.open(dir + "/" + b.file + ".scxml"); std::stringstream s; s << f.rdbuf(); b.src = s.str(); }
    b.mem.reset(new uint64_t[1 << 15]());
    b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), size_t(8) << 15, 0};
    b.c = new (b.arena.alloc(sizeof(Chart), 16)) Chart();
    Hooks h;
    h.ctx = &b;
    h.send = on_send;
    h.trace = [](void* x, int, Trace t, uint16_t, uint16_t, const char* s) { if (t == Trace::Error) printf("%s：%s\n", static_cast<Box*>(x)->file.c_str(), s), exit(1); };
    h.on_enter = [](void* x, int, const char* s) { seen.insert(static_cast<Box*>(x)->file + "." + s); };
    h.on_invoke = [](void*, int, const char*, const char*, const char*) { gdb_on = true; };
    h.on_cancel = [](void*, int, const char*) { gdb_ending = true; };
    const char* err = nullptr;
    if (!b.c->load(b.src.data(), b.src.size(), b.arena, 0, h, &err)) printf("%s 讀不懂：%s\n", b.file.c_str(), err), exit(1);
}
// 動作的結果走內部佇列：這裡用「馬上送」代替，中間不會插進別的 event
bool bad(unsigned n) { return !calm && !rnd(n); }
const char* result(Box& b) {
    if (&b == &dbg) return in(b, "attach") ? (bad(8) ? "console.none" : "console.ok") : in(b, "flushing") ? "done" : nullptr;
    if (&b == &box) {
        const bool known = !bad(6);
        if (in(b, "sending") || in(b, "arming") || in(b, "clearing")) return known ? "done" : "error.unknown";
        if (in(b, "continuing")) return watch_gdb[box_id] ? "error.busy" : in(target[box_id], "halted") ? "done" : "error.running";
        return in(b, "answering") ? "done" : nullptr;
    }
    for (int i = 0; i < kServices; ++i) {
        if (&b == &target[i]) {
            if (in(b, "noting") || in(b, "skipping") || in(b, "resuming") || in(b, "releasing")) return bad(6) ? "error.write" : "done";
            if (in(b, "joining")) return in(service[i], "running") || in(service[i], "inspecting") || in(service[i], "held") ? "done" : "error.absent";
        }
        if (&b == &service[i]) {
            if (in(b, "adopt")) return "table.new";
            if (in(b, "waiting")) return "deps.ready";
            if (in(b, "stopping")) return "done";
        }
    }
    return nullptr;
}
void open_gdb() {
    if (!gdb_on || gdb.c) return;
    load(gdb);
    gdb.c->start();
}
void close_gdb(bool finished) { // W3C：取消子圖時要做它的 onexit
    if (!finished && gdb.c && gdb.c->is("session")) { on_send(&gdb, 0, "watch.off", "#_target"); }
    gdb.c = nullptr;
    gdb_on = gdb_ending = false;
}
void settle(Box& b) {
    for (int n = 0; b.c; ++n) {
        if (n > 50) printf("%s 停不下來\n", b.file.c_str()), exit(1);
        const char* r = result(b);
        if (!r) break;
        b.c->send(r);
    }
}
void fire(Box& b, const string& ev) {
    if (!b.c || !b.c->running()) return;
    b.names.push_back(ev);
    if (b.names.size() > 64) b.names.pop_front();
    b.c->send(b.names.back().c_str());
    if (ev == "watch.off" && b.id >= 0 && !watchers(b.id)) b.c->send("watchers.none");
    settle(b);
    if (&b == &gdb && !b.c->running()) { close_gdb(true); b.c = nullptr; inner.push_back({&dbg, "done.invoke.gdb"}); }
    if (gdb_ending) close_gdb(false);
    open_gdb();
}
void run_inner() { for (int n = 0; !inner.empty(); ++n) { if (n > 500) printf("圖和圖之間停不下來\n"), exit(1); auto [b, e] = inner.front(); inner.pop_front(); fire(*b, e); } }

void start_debugd() {
    inner.clear();
    gdb.c = nullptr;
    gdb_on = gdb_ending = false;
    for (int i = 0; i < kServices; ++i) { watch_gdb[i] = watch_panel[i] = false; target[i].id = i; load(target[i]); target[i].c->start(); }
    load(box); box.c->start();
    load(dbg); dbg.c->start(); settle(dbg);
}
void crash_debugd() {
    to_dbg.clear();
    if (!keep_ring) to_init.clear(); // z-init 先清掉它留下的命令，再告訴每支服務
    for (auto& s : service) { fire(s, "target.gone"); }
    to_dbg.clear();
    start_debugd();
}
void deliver(bool a) {
    auto& q = a ? to_dbg : to_init;
    if (q.empty()) return;
    const Note n = q.front();
    q.pop_front();
    if (a) { fire(target[n.id], n.ev); run_inner(); } else fire(service[n.id], n.ev);
}
void flush() { for (int n = 0; !to_dbg.empty() || !to_init.empty(); ++n) { if (n > 2000) printf("兩個程式之間停不下來\n"), exit(1); deliver(to_dbg.empty() ? false : to_init.empty() ? true : rnd(2)); } }
void fault(int id, bool trap) { // 服務停住：z-init 先知道，再告訴 z-debugd
    if (!in(service[id], "running")) return;
    fire(service[id], "fault");
    to_dbg.push_back({id, trap ? "service.trap" : "service.fault"});
}
void say(const string& s) { story.push_back(s); }
void step() {
    const int id = rnd(kServices);
    const string who = " z-" + string(1, char('a' + id));
    switch (rnd(17)) {
    case 0: case 1: case 2: deliver(true); break;
    case 3: case 4: case 5: deliver(false); break;
    case 6: say("當掉" + who); fault(id, false); break;
    case 7: if (watchers(id)) { say("停在停點" + who); fault(id, true); } break;
    case 8: if (in(service[id], "starting")) fire(service[id], "ready"); break;
    case 9: if (in(service[id], "inspecting")) { say("500 ms 到" + who); fire(service[id], "timeout"); } break;
    case 10: if (in(target[id], "holding")) { say("留住它等了 1 秒" + who); fire(target[id], "timeout"); run_inner(); } break;
    case 11: if (in(dbg, "text")) { gdb_id = id; say("gdb" + who); fire(dbg, "cmd.gdb"); run_inner(); } break;
    case 12: case 13: if (gdb.c) { static const char* const e[] = {"gdb.continue", "gdb.step", "gdb.interrupt", "gdb.detach", "gdb.kill", "gdb.escape"}; const char* x = e[rnd(6)]; say(x); fire(gdb, x); run_inner(); } break;
    case 14: case 15: { static const char* const e[] = {"host.event", "host.stop.set", "host.stop.clear", "host.continue", "host.unknown", "host.reload"}; const char* x = e[rnd(6)]; if (!in(box, "idle")) break; box_id = id; say(x + who); fire(box, x); run_inner(); if (in(box, "reloading")) { static const char* const a[] = {"reload.ok", "reload.failed", "timeout"}; fire(box, a[rnd(3)]); } break; }
    default:
        if (rnd(4) == 0) { say("z-debugd 當掉"); crash_debugd(); }
        else if (rnd(6) == 0) { say("核心收回序列埠"); fire(dbg, "console.lost"); run_inner(); }
        else if (rnd(3) == 0) { say("z-shell 重啟" + who); fire(service[id], "cmd.restart"); }
    }
}
// 兩邊的通道都空了，兩邊對「停著」的看法就要一致
const char* wrong() {
    for (int i = 0; i < kServices; ++i) {
        const bool held = in(service[i], "held");
        if (held && in(target[i], "free")) return "服務停著，可是沒有人在看，永遠不會繼續";
        if (held && !in(target[i], "halted")) return "服務停著，z-target 不知道";
        if (!held && in(target[i], "halted")) return "z-target 說停著，服務其實沒有停";
        if (gdb.c && gdb_id == i && in(gdb, "halted") && !in(target[i], "halted")) return "gdb 以為停著，其實沒有";
        if (gdb.c && gdb_id == i && in(gdb, "connecting") && !in(target[i], "holding")) return "gdb 一直等不到它停住";
        if (watchers(i) == 0 && in(target[i], "watched")) return "沒有人在看，z-target 沒有放開";
    }
    if (in(dbg, "gdb") != (gdb.c != nullptr)) return "主圖和 z-gdb 對不上";
    return nullptr;
}
int fail(int round, const char* why) {
    printf("第 %d 輪：%s\n", round, why);
    for (auto& s : story) printf("  %s\n", s.c_str());
    for (int i = 0; i < kServices; ++i) for (Box* b : {&service[i], &target[i]}) for (int k = 0; k < b->c->state_count(); ++k) if (b->c->state_id(k) && b->c->is(b->c->state_id(k))) printf("  [%s %d] %s\n", b->file.c_str(), i, b->c->state_id(k));
    return 1;
}
int main(int argc, char** argv) {
    dir = argv[1];
    keep_ring = argc > 2;
    for (auto& s : service) s.file = "z-service";
    for (auto& t : target) t.file = "z-target";
    dbg.file = "z-debugd"; gdb.file = "z-gdb"; box.file = "z-mailbox";
    constexpr int kRounds = 20000;
    for (int round = 0; round < kRounds; ++round) {
        to_dbg.clear(); to_init.clear(); story.clear(); calm = false;
        for (int i = 0; i < kServices; ++i) { service[i].id = i; load(service[i]); service[i].c->start(); settle(service[i]); fire(service[i], "ready"); }
        start_debugd();
        for (int i = 0, n = rnd(120); i < n; ++i) {
            step();
            if (rnd(6) == 0) { flush(); if (const char* w = wrong()) return fail(round, w); }
        }
        calm = true;
        flush();
        if (gdb.c) { say("（收尾）gdb.detach"); fire(gdb, "gdb.detach"); run_inner(); }
        for (box_id = 0; box_id < kServices; ++box_id) { fire(box, "host.stop.clear"); run_inner(); }
        for (int k = 0; k < 6; ++k) { flush(); for (auto& s : service) { if (in(s, "starting")) fire(s, "ready"); if (in(s, "inspecting")) fire(s, "timeout"); } }
        for (int i = 0; i < kServices; ++i) if (!in(service[i], "running") || !in(target[i], "free")) return fail(round, "收尾後沒有回到正常");
        if (!in(dbg, "text") && !in(dbg, "quiet")) return fail(round, "序列埠沒有回到文字模式");
        if (!in(box, "idle")) return fail(round, "信箱卡住");
    }
    printf("除錯流程 %d 輪，都對得上；走過 %zu 個 state\n", kRounds, seen.size());
    for (const char* f : {"z-debugd", "z-gdb", "z-target", "z-mailbox"}) { Box b; b.file = f; load(b); for (int k = 1; k < b.c->state_count(); ++k) if (!seen.count(string(f) + "." + b.c->state_id(k))) printf("  沒走到 %s.%s\n", f, b.c->state_id(k)); }
}
