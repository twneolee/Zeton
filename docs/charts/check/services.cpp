// 基本服務放在一起跑：磁碟、USB、鍵盤、網路、TLS、張量池，每一份圖都是真的（z-disk、z-volume、z-keys、z-link、z-tcp、z-tls、z-usbdev、z-stick 要用才開）。
// 隨機當掉、拔插（拔掉換一支、快到對方沒發現）、網路線、裝置出錯、開關連線、卸載。服務之間的通道一對一條、先進先出，先後隨機，偶爾會掉；重啟時不清。
// 安靜下來後檢查：插著的都能用、用的是現在插著的那顆、拔掉的都放開、沒有連線或裝置圖卡著、網路和鍵盤的狀態對得上。
// 對照：第二個參數是一份改過的圖的資料夾，一樣的檢查要失敗。
#include <zeton/scxml/arena.h>
#include <zeton/scxml/chart.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
using namespace zeton::scxml;
using std::string;

std::mt19937 rng(3);
unsigned rnd(unsigned n) { return rng() % n; }
bool calm;
string dir;
std::vector<string> story;
std::set<string> seen, expected;
std::map<string, string> texts;

// ---- 外面的世界 ----
struct Port { int disk = 0; int plug = 0; char kind = 0; }; // kind：s 隨身碟、k 鍵盤、x 不支援、0 沒插；disk = 哪一支；plug = 第幾次插上
Port port[3];
int cable[2]; // 第幾次接上網路線，每次都當成換了一個網路
int serial_no;            // 每支隨身碟的識別碼
bool blk_present, wire[2], nic_ok[2], ps2, hci, dhcp;
int pool_owner[3];        // 張量池：三個使用者各拿著哪一代的緩衝（0 = 沒有）
int user_gen[3];

struct Box {
    string chart, host, peer; int num = 0; std::unique_ptr<uint64_t[]> mem; Arena arena; Chart* c = nullptr; std::deque<string> names;
    int id = 0, plug = 0, limit = 0, link = -1, fresh = 1; bool dead = false, want_static = false; std::set<int> pending; Box* down = nullptr; string why;
};
struct Host { bool alive = false; int gen = 0; std::list<std::unique_ptr<Box>> boxes; std::map<string, int> saw; };
std::map<string, Host> hosts;
const std::vector<string> kHosts = {"z-devd", "z-blkd", "z-fsd", "z-inputd", "z-nicd.0", "z-nicd.1", "z-netd", "z-tlsd", "z-tensor-pool", "z-usbd", "z-usbblkd"};
std::map<string, std::vector<string>> pals = {{"z-fsd", {"z-blkd", "z-usbblkd"}}, {"z-inputd", {"z-usbd"}}, {"z-netd", {"z-nicd.0", "z-nicd.1", "z-tlsd"}}, {"z-tlsd", {"z-netd"}}, {"z-usbblkd", {"z-usbd"}}};
struct Msg { string ev; int num, tag; };
std::map<std::pair<string, string>, std::deque<Msg>> ring;
std::deque<std::pair<Box*, string>> inner;

bool in(const Box& b, const char* s) { return b.c && b.c->is(s); }
string where(const Box& b) { string r; for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k) && b.c->is(b.c->state_id(k))) r += string(" ") + b.c->state_id(k); return r; }
[[noreturn]] void die(const string& why) {
    printf("%s\n", why.c_str());
    for (size_t i = story.size() > 45 ? story.size() - 45 : 0; i < story.size(); ++i) printf("  %s\n", story[i].c_str());
    for (auto& [h, H] : hosts) for (auto& b : H.boxes) printf("  [%s/%s %s#%d]%s\n", h.c_str(), b->chart.c_str(), b->peer.c_str(), b->num, where(*b).c_str());
    for (int i = 0; i < 3; ++i) printf("  孔 %d：%c 磁碟 %d 第 %d 次\n", i, port[i].kind ? port[i].kind : '-', port[i].disk, port[i].plug);
    exit(1);
}
Box& main_of(const string& h) { return *hosts[h].boxes.front(); }
int count(const string& h, const char* chart, const char* st) { int n = 0; for (auto& b : hosts[h].boxes) n += !b->dead && b->chart == chart && in(*b, st); return n; }
void fire(Box& b, const string& ev);
void raise(Box& b, const string& ev) { inner.push_back({&b, ev}); }
void put(const string& from, const string& to, const string& ev, int num, int tag) { if (calm || rnd(10)) ring[{from, to}].push_back({ev, num, tag}); }
void on_send(void* x, int, const char* e, const char* t) {
    Box& b = *static_cast<Box*>(x);
    const string to = t + 1;
    if (to == "_parent") { raise(main_of(b.host), e); return; }
    const string h = to == "_peer" ? b.peer : to;
    if (!hosts.count(h)) return; // z-shell 另外有 shell.cpp
    put(b.host, h, e, b.num, b.plug);
}
Box* make(const string& host, const string& chart, const string& peer, int num, int plug = 0) {
    auto& H = hosts[host];
    H.boxes.push_back(std::make_unique<Box>());
    Box& b = *H.boxes.back();
    b.chart = chart; b.host = host; b.peer = peer; b.num = num;
    if (chart == "z-usbdev") plug = port[num].plug;
    b.plug = plug;
    string& s = texts[chart];
    if (s.empty()) { std::ifstream f(dir + "/next/" + chart + ".scxml"); if (!f || string(chart) == "z-inputd") { f.close(); f.clear(); f.open(dir + "/" + chart + ".scxml"); } std::stringstream q; q << f.rdbuf(); s = q.str(); }      // z-inputd 測現在的，桌面用的新版在 desktop.cpp
    b.mem.reset(new uint64_t[1 << 12]());
    b.arena = Arena{reinterpret_cast<uint8_t*>(b.mem.get()), size_t(8) << 12, 0};
    b.c = Chart::create(b.arena);
    Hooks h; h.ctx = &b; h.send = on_send;
    h.on_enter = [](void* p, int, const char* s) { Box& b = *static_cast<Box*>(p); b.fresh = 1; seen.insert(b.chart + "." + s); };
    h.on_transition = [](void* p, int, const char*, const char* e) { Box& b = *static_cast<Box*>(p); if (b.chart == "z-tensor-pool" && e && !strncmp(e, "peer.down.", 10)) b.pending.insert(e[16] - '0'); if (b.chart == "z-link" && e && !strcmp(e, "nicd.on")) b.limit = 1; }; // 圖收了才記得
    const char* err = nullptr;
    if (!b.c->load(s.data(), s.size(), b.arena, 0, h, &err)) printf("%s 讀不懂：%s\n", chart.c_str(), err), exit(1);
    for (int k = 1; k < b.c->state_count(); ++k) if (b.c->state_id(k)) expected.insert(chart + "." + b.c->state_id(k));
    b.c->start();
    fire(b, "nothing");
    return &b;
}
Box* find(const string& host, const string& chart, const string& peer, int num) { for (auto& b : hosts[host].boxes) if (!b->dead && b->chart == chart && b->peer == peer && b->num == num) return b.get(); return nullptr; }
bool bad(unsigned n) { return !calm && !rnd(n); }
// 磁碟現在真的是哪一顆（0 = 讀不到）。請求帶著號碼和第幾次插上，對不上驅動就拒絕
Box* driver(const Box& d) { if (!hosts[d.peer].alive) return nullptr; Box* b = d.peer == "z-blkd" ? &main_of("z-blkd") : find("z-usbblkd", "z-stick", "z-usbd", d.num); return b && in(*b, "ready") ? b : nullptr; }
int media(const Box& d) { Box* b = driver(d); if (!b) return 0; if (d.peer == "z-blkd") return 1000; return port[d.num].kind == 's' && port[d.num].plug == b->plug && d.plug == b->plug ? port[d.num].disk : 0; }

bool usb_has(const Box& b, const char*, const char* st) { Box* d = hosts["z-usbd"].alive ? find("z-usbd", "z-usbdev", "", b.num) : nullptr; return d && in(*d, st) && d->plug == b.plug; } // 對方給的佇列還在不在
bool alone(const string& h) { int n = 0; for (auto& b : hosts[h].boxes) n += !b->dead; return n < 2; }

// ---- 動作做完的結果：剛進這個 state（fresh）時問一次，回空字串就是在等 ----
string result(Box& b) {
    const string& c = b.chart;
    auto lim = [&](unsigned n) { if (calm) return "done"; return ++b.limit > int(n) ? "limit" : "done"; };
    if (c == "z-devd") return in(b, "idle") ? "" : bad(6) ? "error.table" : "done";
    if (c == "z-blkd" || c == "z-nicd") {
        const bool there = c == "z-blkd" ? blk_present : nic_ok[b.host.back() - '0'];
        if (in(b, "taking")) return bad(80) ? "error.busy" : "done";
        if (in(b, "probing")) return !there ? "error.absent" : bad(8) ? "error.device" : "done";
        if (in(b, "queueing")) return bad(10) ? "error.device" : "done";
        if (in(b, "resetting")) return lim(3);
        if (in(b, "unplugged") && wire[b.host.back() - '0']) { b.plug = cable[b.host.back() - '0']; return "wire.up"; }
        return "";
    }
    if (c == "z-disk") {
        const int m = media(b);
        if (in(b, "scanning")) { if (!m) return "error.absent"; if (bad(12)) return "error.table"; b.id = m; return "done"; }
        if (in(b, "verifying")) return !m ? "error.absent" : m != b.id ? "error.changed" : "done";
        return "";
    }
    if (c == "z-volume") {
        if (in(b, "checking")) return bad(8) ? "error.format" : rnd(4) ? "done" : "volume.dirty";
        if (in(b, "repairing")) return bad(5) ? "error.damaged" : "done";
        if (in(b, "unmounting")) return bad(3) ? "error.write" : !bad(2) ? "done" : "";
        return "";
    }
    if (c == "z-keys") {
        const bool usb = !b.peer.empty();
        if (in(b, "probing")) return !(usb ? b.plug > 0 : b.num == 0 && ps2) ? "error.absent" : bad(8) ? "error.device" : "done";
        if (in(b, "resetting")) return lim(3);
        return "";
    }
    if (c == "z-link") {
        if (in(b, "choosing")) return b.num ? "use.static" : "use.dhcp"; // 第二張卡用固定位址
        if (in(b, "discover")) return dhcp && !bad(4) ? "dhcp.offer" : "";
        if (in(b, "request") || in(b, "renewing")) return !dhcp || bad(5) ? "" : bad(5) ? "dhcp.nak" : "dhcp.ack";
        if (in(b, "probing")) { b.id = b.plug; return bad(8) ? "address.taken" : "done"; }
        return "";
    }
    if (c == "z-tcp") {
        if (in(b, "choosing")) return "dial.out"; // 別人連進來的在 web.cpp
        if (in(b, "resolving")) return bad(6) ? "error.name" : "done";
        if (in(b, "connecting")) return bad(5) ? "error.refused" : !bad(4) ? "tcp.connected" : "";
        if (in(b, "closing")) return !bad(3) ? "tcp.closed" : "";
        return "";
    }
    if (c == "z-tlsd") return in(b, "preparing") ? (bad(8) ? "error.random" : "done") : "";
    if (c == "z-tls") {
        if (in(b, "choosing")) return "dial.out";
        if (in(b, "dialing")) { // 對 z-netd 的 Call：當場知道行不行
            if (!hosts["z-netd"].alive || !in(main_of("z-netd"), "online")) return "error.absent";
            if (!b.down) { static int n = 0; b.link = ++n; b.down = make("z-netd", "z-tcp", "z-tlsd", b.link); }
            return "";
        }
        if (in(b, "shaking")) return bad(4) ? "error.cert" : !bad(4) ? "done" : "";
        if (in(b, "closing")) return !bad(4) ? "done" : "";
        return "";
    }
    if (c == "z-tensor-pool") {
        if (in(b, "restoring")) return bad(2) ? "" : bad(8) ? "error.ledger" : "done";
        if (in(b, "serving")) return b.pending.empty() ? "" : "reclaim.pending";
        if (in(b, "reclaiming")) { for (int u : std::exchange(b.pending, {})) if (pool_owner[u] != user_gen[u]) pool_owner[u] = 0; return bad(2) ? "" : bad(15) ? "error.ledger" : "done"; } // 有時候要做一陣子
        if (in(b, "rebuilding")) { for (int& o : pool_owner) o = 0; b.pending.clear(); return bad(12) ? "error.memory" : "done"; }
        return "";
    }
    if (c == "z-usbd") {
        if (in(b, "taking")) return !hci ? "error.absent" : bad(40) ? "error.firmware" : "done";
        if (in(b, "setup")) return bad(8) ? "error.device" : "done";
        if (in(b, "resetting")) return lim(3);
        return "";
    }
    if (c == "z-usbdev") {
        if (in(b, "addressing")) return bad(6) ? "error.device" : !bad(5) ? "done" : "";
        if (in(b, "retrying")) return lim(3);
        if (in(b, "choosing")) { const char k = port[b.num].kind; return b.num == 2 && !b.id && k ? (b.id = 1, k == 's' ? "device.storage" : k == 'k' ? "device.keyboard" : "error.unsupported") : k == 's' ? "device.storage" : k == 'k' ? "device.keyboard" : k == 'h' ? "device.hub" : "error.unsupported"; }
        return "";
    }
    if (c == "z-stick") return in(b, "identifying") ? (!usb_has(b, "z-usbdev", "storage") ? "error.absent" : bad(8) ? "error.size" : !bad(5) ? "done" : "") : "";
    return "";
}
void ports(Box& usbd) { // z-usbd 看每個孔：多的開、少的收
    if (!in(usbd, "ready")) return;
    for (int i = 0; i < 3; ++i) {
        Box* d = find("z-usbd", "z-usbdev", "", i);
        if (d && (!port[i].kind || d->plug != port[i].plug)) { fire(*d, "port.gone"); d = nullptr; }
        if (!d && port[i].kind) make("z-usbd", "z-usbdev", "", i);
    }
}
void after(Box& b, const string& ev) { // 主圖的函式要做的事：數一數、開新的、收掉結束的
    const string& h = b.host;
    if (b.chart == "z-fsd" && ev == "volume.lost" && !count(h, "z-volume", "mounted")) raise(b, "volumes.none");
    if (b.chart == "z-netd" && ev == "address.lost") {
        for (auto& t : hosts[h].boxes) if (t->chart == "z-tcp" && !t->dead && (t->num % 2 == 0 || !count(h, "z-link", "up"))) raise(*t, "address.lost");
        if (!count(h, "z-link", "up")) raise(b, "addresses.none");
    }
    if (b.chart == "z-inputd" && (ev == "source.lost" || ev == "source.none") && !count(h, "z-keys", "ready")) raise(b, count(h, "z-keys", "probing") + count(h, "z-keys", "resetting") ? "sources.lost" : "sources.none");
    if (b.chart == "z-usbblkd" && ev == "stick.lost" && !count(h, "z-stick", "ready")) raise(b, "sticks.none");
    if (b.chart == "z-usbd") {
        if (ev == "port.change" || in(b, "ready")) ports(b);
        if (!in(b, "ready")) for (auto& d : hosts[h].boxes) if (d->chart == "z-usbdev" && !d->dead) raise(*d, "port.gone");
        if (ev == "inputd.query" || ev == "usbblkd.query") for (auto& d : hosts[h].boxes) if (d->chart == "z-usbdev" && !d->dead) raise(*d, "say.again");
    }
    if (b.chart == "z-disk") for (auto& v : hosts[h].boxes) if (v->chart == "z-volume" && v->peer == b.peer && v->num / 10 == b.num) {
        const bool on = in(b, "attached");
        if (on && in(*v, "absent") && v->id != b.id) { v->id = b.id; raise(*v, "volume.found"); }
        if (!on && v->id) { v->id = 0; raise(*v, "volume.gone"); }
    }
    if (in(b, "gone") || in(b, "closed")) b.dead = true;
}
void fire(Box& b, const string& ev) {
    if (b.dead || !b.c || !b.c->running()) return;
    b.names.push_back(ev);
    if (b.names.size() > 64) b.names.pop_front();
    b.c->send(b.names.back().c_str());
    for (int n = 0; b.fresh; ++n) {
        if (n > 80) die(b.chart + " 的動作停不下來");
        b.fresh = 0;
        const string r = result(b);
        after(b, r);
        if (!r.empty() && !b.dead) { b.names.push_back(r); b.c->send(b.names.back().c_str()); }
    }
    after(b, ev);
}
void run() {
    for (int n = 0; !inner.empty(); ++n) { if (n > 3000) die("服務裡面停不下來"); auto [b, e] = inner.front(); inner.pop_front(); fire(*b, e); }
}
void sweep() { run(); for (auto& [h, H] : hosts) H.boxes.remove_if([](auto& b) { return b->dead; }); for (auto& [h, H] : hosts) for (auto& b : H.boxes) if (b->chart == "z-tls") { b->down = nullptr; if (H.alive && b->link >= 0 && hosts["z-netd"].alive) b->down = find("z-netd", "z-tcp", "z-tlsd", b->link); } }
void start(const string& h) {
    Host& H = hosts[h]; H.alive = true; ++H.gen; H.saw.clear();
    make(h, h.rfind("z-nicd", 0) == 0 ? "z-nicd" : h, "", 0);
    if (h == "z-tensor-pool") for (int u = 0; u < 3; ++u) if (pool_owner[u] && pool_owner[u] != user_gen[u]) fire(main_of(h), "peer.down.z-user" + std::to_string(u)); // 從帳本看到上一代的
    if (h == "z-fsd") { make(h, "z-volume", "z-blkd", 0); make(h, "z-volume", "z-blkd", 1); make(h, "z-disk", "z-blkd", 0); for (int i = 0; i < 3; ++i) { make(h, "z-volume", "z-usbblkd", i * 10); make(h, "z-disk", "z-usbblkd", i); } }
    if (h == "z-inputd") { make(h, "z-keys", "", 0); make(h, "z-keys", "", 1); for (int i = 0; i < 3; ++i) make(h, "z-keys", "z-usbd", i); }
    if (h == "z-netd") for (int i = 0; i < 2; ++i) make(h, "z-link", "z-nicd." + std::to_string(i), i);
    sweep();
}
void crash(const string& h) { hosts[h].alive = false; for (auto i = inner.begin(); i != inner.end();) i = i->first->host == h ? inner.erase(i) : i + 1; hosts[h].boxes.clear(); if (h.rfind("z-nicd", 0) == 0 || h == "z-blkd") {} sweep(); }
void look(const string& h) { // 對方在不在：一定看得到最後的結果
    if (!hosts[h].alive) return;
    for (const string& p : pals[h]) {
        const int now = hosts[p].alive ? hosts[p].gen : 0, old = hosts[h].saw[p];
        if (now == old) continue;
        hosts[h].saw[p] = now;
        for (const char* k : {"peer.down.", "peer.up."}) {
            if (k[5] == 'd' ? !old : !now) continue;
            std::vector<Box*> all; for (auto& b : hosts[h].boxes) if (b.get() == hosts[h].boxes.front().get() || b->peer == p) all.push_back(b.get());
            for (Box* b : all) { if (b->chart == "z-keys" && k[5] == 'd') b->plug = 0; fire(*b, k + p); }
            sweep();
        }
    }
}
void deliver(const string& from, const string& to) {
    auto& q = ring[{from, to}];
    if (q.empty() || !hosts[to].alive) return;
    const Msg m = q.front(); q.pop_front();
    Box* b = nullptr; Box& top = main_of(to);
    if (to == "z-fsd") { b = find(to, "z-disk", from, m.num); if (m.ev == "disk.ready") b->plug = m.tag; } // 請求帶著最近一次 disk.ready 說的「第幾次插上」
    else if (to == "z-inputd" && m.ev.rfind("usbdev.", 0) == 0) {
        b = find(to, "z-keys", from, m.num);
        const bool other = b->plug && b->plug != m.tag && m.ev == "usbdev.found";
        b->plug = m.ev == "usbdev.found" ? m.tag : 0;
        fire(*b, m.ev);
        if (other) fire(*b, "keys.replaced");
        sweep(); return;
    }
    else if (to == "z-netd" && from != "z-tlsd") {
        b = find(to, "z-link", from, from.back() - '0');
        const bool same = b->plug == m.tag; // 第幾次接上線
        if (m.ev == "nicd.up" || m.ev == "nicd.on") b->plug = m.tag;
        b->limit = 0;
        fire(*b, m.ev);
        if (b->limit && !same) fire(*b, "link.changed");
        sweep(); return;
    }
    else if (to == "z-usbblkd" && from == "z-usbd") {
        b = find(to, "z-stick", from, m.num);
        if (m.ev == "usbdev.found") { if (!b) { make(to, "z-stick", from, m.num, m.tag); sweep(); return; } fire(*b, m.ev); if (b->plug != m.tag) { b->plug = m.tag; fire(*b, "stick.replaced"); } sweep(); return; }
        if (!b) return;
    } else if (to == "z-usbblkd" && m.ev == "disk.query") {
        top.num = m.num; // 回答帶著問的人給的號碼
        fire(top, m.ev);
        if (in(top, "serving")) { b = find(to, "z-stick", "z-usbd", m.num); if (b && in(*b, "ready")) fire(*b, "say.again"); else put(to, from, "disk.none", m.num, 0); }
        sweep(); return;
    }
    fire(b ? *b : top, m.ev);
    sweep();
}
void io(Box& d) { // 讀寫：Call 帶著號碼；驅動不在或對不上就回錯誤
    if (!in(d, "serving")) return;
    const int m = media(d);
    if (!m) { fire(d, "error.absent"); sweep(); return; }
    if (m != d.id) die("讀寫送到換過的另一顆磁碟");
}
void time_passes(Box& b) {
    const string& c = b.chart;
    if ((c == "z-disk" && (in(b, "waiting") || in(b, "absent") || in(b, "paused"))) || (c == "z-volume" && in(b, "unmounting")) || (c == "z-link" && (in(b, "waiting") || in(b, "discover") || in(b, "request") || in(b, "conflicted") || in(b, "up") || in(b, "absent"))) ||
        (c == "z-tcp" && !in(b, "open") && !in(b, "receiving_done")) || c == "z-tlsd" || (c == "z-tls" && !in(b, "open")) || (c == "z-usbdev" && (in(b, "settling") || in(b, "addressing"))) || c == "z-usbblkd" || (c == "z-stick" && in(b, "identifying")) || (c == "z-inputd"))
        fire(b, "timeout");
    if (c == "z-link" && in(b, "renewing") && (calm || rnd(2))) fire(b, "lease.expired");
    sweep();
}
void poll(Box& b) { // 動作裡定時看的事
    if (b.chart == "z-tls") {
        if (in(b, "dialing")) { if (!b.down) fire(b, "error.refused"); else if (in(*b.down, "open")) fire(b, "tcp.connected"); }
        else if (!b.down || in(*b.down, "closed")) fire(b, in(b, "open") ? "error.cut" : "error.lost");
        else if (in(*b.down, "receiving_done") && in(b, "open")) fire(b, "tls.finished");
    }
    if (b.chart == "z-tcp" && !b.peer.empty()) { bool owner = false; for (auto& t : hosts["z-tlsd"].boxes) owner |= t->chart == "z-tls" && t->link == b.num && !in(*t, "closing"); if (!owner) fire(b, "cmd.close"); }
    if (b.chart == "z-nicd") { const int i = b.host.back() - '0'; if (in(b, "linked") && !wire[i]) fire(b, "wire.down"); if (in(b, "unplugged") && wire[i]) { b.plug = cable[i]; fire(b, "wire.up"); } if (in(b, "linked") && b.plug != cable[i]) fire(b, "wire.down"); }
    if (b.chart == "z-usbd" && in(b, "ready")) fire(b, "port.change");
    if (b.chart == "z-disk") io(b);
    if (b.chart == "z-tensor-pool" && (in(b, "reclaiming") || in(b, "restoring"))) fire(b, "done");
    if (b.chart == "z-stick" && !usb_has(b, "", "storage")) fire(b, "error.absent");
    if (b.chart == "z-keys" && !b.peer.empty() && !in(b, "absent") && !usb_has(b, "", "keyboard")) { b.plug = 0; fire(b, "error.absent"); }
    sweep();
}
Box* any() { const string& h = kHosts[rnd(kHosts.size())]; if (!hosts[h].alive) return nullptr; auto& L = hosts[h].boxes; auto i = L.begin(); std::advance(i, rnd(L.size())); return i->get(); }
void plug(int i) {
    if (port[i].kind && rnd(3)) { story.push_back("拔掉孔 " + std::to_string(i)); port[i].kind = 0; }
    else { const bool same = port[i].disk && !rnd(4); port[i].kind = "sssskkxh"[rnd(8)]; if (!same) port[i].disk = ++serial_no; ++port[i].plug; story.push_back("插上孔 " + std::to_string(i) + " " + port[i].kind); }
}
void step() {
    if (!rnd(4)) { // 大部分時候跟得上：通道裡的都送完，看一眼誰在，等到的時間也到
        for (int k = 0; k < 6; ++k) for (auto& [key, q] : std::map(ring)) deliver(key.first, key.second);
        for (auto& h : kHosts) if (rnd(3)) look(h);
        for (auto& h : kHosts) { std::vector<Box*> all; for (auto& b : hosts[h].boxes) all.push_back(b.get()); for (Box* b : all) for (auto& x : hosts[h].boxes) if (x.get() == b) { if (in(*b, "settling") || in(*b, "waiting") || in(*b, "addressing")) time_passes(*b); if (b->chart == "z-disk" && rnd(2)) io(*b); break; } }
    }
    Box* b = any();
    switch (rnd(16)) {
    case 0: case 1: case 2: case 3: case 4: { auto i = ring.begin(); if (ring.empty()) break; std::advance(i, rnd(ring.size())); const auto k = i->first; deliver(k.first, k.second); break; }
    case 5: case 6: look(kHosts[rnd(kHosts.size())]); break;
    case 7: { const string h = kHosts[rnd(kHosts.size())]; if (!hosts[h].alive) start(h); else if (!rnd(4)) { story.push_back("當掉 " + h); crash(h); } break; }
    case 8: if (b) time_passes(*b); break;
    case 9: case 10: if (b) poll(*b); break;
    case 11: plug(rnd(3)); break;
    case 12: { const int i = rnd(2); wire[i] = !wire[i]; cable[i] += wire[i]; story.push_back((wire[i] ? "接上網路線 " : "拔掉網路線 ") + std::to_string(i)); break; }
    case 13: if (b) {
        const char* c = b->chart.c_str();
        if (!strcmp(c, "z-blkd") || !strcmp(c, "z-nicd") || !strcmp(c, "z-usbd") || (!strcmp(c, "z-keys") && !b->num)) { story.push_back("裝置出錯 " + b->host); fire(*b, "device.error"); }
        if (!strcmp(c, "z-volume")) fire(*b, rnd(3) ? "cmd.umount" : rnd(2) ? "error.write" : "cmd.mount");
        if (!strcmp(c, "z-link")) fire(*b, rnd(3) ? "lease.renew" : "address.taken");
        if (!strcmp(c, "z-tcp")) fire(*b, rnd(3) ? "tcp.finished" : rnd(2) ? "tcp.reset" : "error.timeout");
        if (!strcmp(c, "z-tls")) fire(*b, "cmd.close");
        if (!strcmp(c, "z-tlsd")) fire(*b, rnd(4) ? "drain.undo" : "drain.start");
        if (!strcmp(c, "z-devd")) fire(*b, "cmd.rescan");
        if (!strcmp(c, "z-stick")) fire(*b, "error.device");
        sweep();
    } break;
    case 14: if (hosts["z-tlsd"].alive && in(main_of("z-tlsd"), "serving") && hosts["z-tlsd"].boxes.size() < 6) { make("z-tlsd", "z-tls", "", 0); sweep(); } break;
    default: { // 張量池的使用者：拿緩衝、當掉、重啟後再拿
        const int u = rnd(3); Box* p = hosts["z-tensor-pool"].alive ? &main_of("z-tensor-pool") : nullptr;
        if (rnd(2)) { if (p && in(*p, "serving")) pool_owner[u] = user_gen[u]; }
        else { ++user_gen[u]; if (p) fire(*p, "peer.down.z-user" + std::to_string(u)); }
        sweep();
    }
    }
}
int main(int, char** argv) {
    dir = argv[1]; if (getenv("SEED")) rng.seed(atoi(getenv("SEED")));
    const int kRounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 3000;
    for (int round = 0; round < kRounds; ++round) {
        story.clear(); ring.clear(); inner.clear(); hosts.clear(); calm = false; serial_no = 1;
        for (Port& p : port) p = Port{};
        blk_present = rnd(6); ps2 = rnd(2); hci = rnd(8); dhcp = rnd(8);
        for (int i = 0; i < 2; ++i) { wire[i] = rnd(2); nic_ok[i] = rnd(5); }
        for (int i = 0; i < 3; ++i) { pool_owner[i] = 0; user_gen[i] = 1; }
        for (auto& h : kHosts) hosts[h];
        for (int i = 0, n = rnd(600); i < n; ++i) step();
        calm = true;
        for (auto& h : kHosts) { // 放棄的、收尾結束的，由人或 z-init 重啟；張量池重啟時補上沒看到的當掉
            if (hosts[h].alive && (in(main_of(h), "broken") || in(main_of(h), "end"))) crash(h);
            if (!hosts[h].alive) start(h);
        }
        for (auto& b : hosts["z-usbd"].boxes) if (in(*b, "ignored")) raise(*b, "port.gone"); // 不支援或試不出來的：重插一次
        for (auto& b : hosts["z-inputd"].boxes) if (b->chart == "z-keys" && in(*b, "broken") && b->peer.empty()) { raise(*b, "peer.down"); raise(*b, "usbdev.found"); } else if (b->chart == "z-keys" && in(*b, "broken") && port[b->num].plug == b->plug) ++port[b->num].plug; // 壞的鍵盤：重插一次
        for (auto& b : hosts["z-fsd"].boxes) if (in(*b, "unusable")) raise(*b, "disk.ready"); 
        run(); sweep();
        fire(main_of("z-tlsd"), "drain.undo"); sweep();
        for (int k = 0; k < 14; ++k) {
            for (int n = 0; n < 60; ++n) for (auto& [key, q] : std::map(ring)) { deliver(key.first, key.second); if (!rnd(4)) look(key.second); }
            for (auto& h : kHosts) look(h);
            for (int pass = 0; pass < 2; ++pass) for (auto& h : kHosts) { std::vector<Box*> all; for (auto& b : hosts[h].boxes) all.push_back(b.get()); for (Box* b : all) { bool still = false; for (auto& x : hosts[h].boxes) still |= x.get() == b; if (still) { pass ? time_passes(*b) : poll(*b); } } }
            for (auto& b : hosts["z-tlsd"].boxes) if (b->chart == "z-tls") raise(*b, "cmd.close");
            for (auto& b : hosts["z-fsd"].boxes) if (b->chart == "z-volume" && (in(*b, "rejected") || in(*b, "unmounted"))) raise(*b, "cmd.mount");
            for (auto& b : hosts["z-usbblkd"].boxes) if (in(*b, "rejected")) raise(*b, "usbdev.found");
            run(); sweep();
        }
        auto ok = [](bool x, const string& why) { if (!x) die(why); };
        ok(in(main_of("z-devd"), "idle"), "z-devd 沒有找完");
        ok(in(main_of("z-blkd"), blk_present ? "ready" : "absent"), "z-blkd 不對");
        for (auto& b : hosts["z-fsd"].boxes) {
            const bool usb = b->peer == "z-usbblkd"; const int n = b->chart == "z-volume" ? b->num / 10 : b->num;
            const int want = !usb ? (blk_present ? 1000 : 0) : hci && port[n].kind == 's' ? port[n].disk : 0;
            if (b->chart == "z-disk") { ok(want ? in(*b, "serving") : in(*b, "absent"), "磁碟的狀態不對"); if (want) ok(b->id == want, "用的不是現在插著的那顆"); }
            if (b->chart == "z-volume") ok(in(*b, want ? "mounted" : "absent"), "分區的狀態不對");
        }
        ok(in(main_of("z-fsd"), count("z-fsd", "z-volume", "mounted") ? "serving" : "empty"), "z-fsd 和分區對不上");
        int usbkeys = 0, sticks = 0; for (Port& p : port) { usbkeys += hci && p.kind == 'k'; sticks += hci && p.kind == 's'; }
        ok(in(main_of("z-inputd"), ps2 || usbkeys ? "ready" : "absent"), "z-inputd 和鍵盤對不上");
        ok(count("z-inputd", "z-keys", "ready") == ps2 + usbkeys, "鍵盤的數目不對");
        ok(count("z-usbblkd", "z-stick", "ready") == sticks && int(hosts["z-usbblkd"].boxes.size()) == sticks + 1, "隨身碟的數目不對");
        ok(in(main_of("z-usbblkd"), sticks ? "serving" : "waiting"), "z-usbblkd 不對");
        int nets = 0;
        for (auto& b : hosts["z-netd"].boxes) if (b->chart == "z-link") { const int i = b->num; const bool up = nic_ok[i] && wire[i] && (i || dhcp); nets += up; if (up) ok(b->id == cable[i], "用的是上一個網路的位址"); ok(up ? in(*b, "up") : !nic_ok[i] ? in(*b, "absent") : wire[i] ? in(*b, "address") : in(*b, "waiting"), "網路卡的位址不對"); }
        ok(in(main_of("z-netd"), nets ? "online" : "offline"), "z-netd 不對");
        ok(in(main_of("z-tlsd"), nets ? "serving" : "offline"), "z-tlsd 不對");
        ok(!count("z-tlsd", "z-tls", "dialing") && hosts["z-tlsd"].boxes.size() == 1 && hosts["z-netd"].boxes.size() == 3, "有連線收不掉");
        ok(in(main_of("z-tensor-pool"), "serving"), "張量池不對");
        for (int u = 0; u < 3; ++u) ok(!pool_owner[u] || pool_owner[u] == user_gen[u], "當掉的那一代還拿著緩衝");
    }
    printf("基本服務 %d 輪，都對得上；走過 %zu 個 state\n", kRounds, seen.size());
    for (auto& s : expected) if (!seen.count(s)) printf("  沒走到 %s\n", s.c_str());
}
