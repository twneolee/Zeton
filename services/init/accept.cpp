// Zeton z-init — 驗收（設計 §10.6）：開機時真的把服務弄壞、修好，再把自己弄死、讓備援接手
//
// 平常每樣做幾十次；開機檔裡有 services/stress 時做設計要求的次數（重啟 1000 次、隨機弄死主 z-init 300 次）。
// 做到哪裡記在 Table::phase：主的死掉以後，接手的那隻從那裡接著檢查。
#include "init.h"
#include <zeton/trace.h>

namespace zeton::zi {

namespace {
enum : uint32_t { kStart = 0, kFaulted, kStuck, kPoison, kDamaged, kFixSwitch, kFixUndo, kFixTry, kJobTaken, kAddPrepare, kAddTry, kAddRemove, kStorm, kDone = 100 };
enum : uint32_t { kInjectFault = 1, kInjectSpin, kInjectDamage, kInjectBoth };

void derail(int instance, uint64_t pc) { // 讓那隻從 pc 跑下去，不管它正在做什麼
    const uint32_t t = kInstance[instance].thread;
    call(t, Method::Suspend);
    call(t, Method::SetRegs, pc, kStackTop - 64, 0);
    call(t, Method::Resume);
}
constexpr uint64_t kNowhere = 8; // 空指標那一頁，跳過去就故障

int demo, echo, old, peer, dbg, gfx, taiji, yang, yin;
bool stress() { return find_file("services/stress"); }

Entry& entry(int id) { return table().e[id]; }
bool in(int id, const char* want) {
    char st[64], ev[48];
    copy_status(id, st, ev);
    return entry(id).state == State::Running && status_of(id).magic == svc::kStatusMagic && !ev[0] && eq(st, want);
}
bool goes(int id, const char* event, const char* want, uint64_t limit = 3000) { return send_event(id, event) && until([&] { return in(id, want); }, limit); }
bool idle(uint64_t limit = 3000) { return until([] { return in(demo, "idle"); }, limit); }
// 讓它故障一次，等它重啟好
bool crash(const char* event) {
    const uint32_t n = entry(demo).restarts;
    g_last = LastFault{};
    return send_event(demo, event) && until([&] { return entry(demo).restarts == n + 1 && in(demo, "idle"); }, 3000);
}

void kill(int id) { kill_service(id); }

// 和模擬器面板送的命令走同一條路：共用頁 → z-debugd 的 z-mailbox → z-target → z-init
trace::Ack host(trace::Command cmd, int id, const char* body) {
    abi::HostMail& m = host_mail();
    if (!until([&] { return m.state == abi::HostMail::Empty; }, 1000)) return trace::Ack::BadRequest;
    uint32_t n = 0;
    for (const char* p = g_services[id].name; *p; ++p) m.text[n++] = *p;
    m.text[n++] = 0;
    for (const char* p = body; *p; ++p) m.text[n++] = *p;
    m.text[n] = 0;
    m.len = n;
    m.cmd = uint32_t(cmd);
    svc::fence();
    m.state = abi::HostMail::Asked;
    const bool ok = until([&] { return m.state == abi::HostMail::Answered; }, 3000);
    const auto a = trace::Ack(m.ack);
    m.state = abi::HostMail::Empty;
    return ok ? a : trace::Ack::BadRequest;
}
bool held(int id) { return entry(id).state == State::Held; }
void check_stops() {
    using trace::Command, trace::Ack;
    // 五種停點
    static const struct { const char *stop, *event, *at, *then; svc::Stop kind; } stops[] = {
        {"1work", "work", "idle", "work", svc::Stop::Event}, {"2work", "back", "", "idle", svc::Stop::Exit}, {"3idle", "work", "idle", "work", svc::Stop::Transition},
        {"4idle", "back", "idle", "idle", svc::Stop::Enter}, {"5", "ping", "idle", "idle", svc::Stop::Exec}};
    bool ok = until([] { return life_in(dbg, "running"); }, 3000) && idle();
    const uint32_t gen = entry(demo).generation;
    for (const auto& s : stops) {
        ok = ok && host(Command::SetStop, demo, s.stop) == Ack::Ok && host(Command::Event, demo, s.event) == Ack::Ok && until([] { return held(demo); }, 1000);
        char st[64], ev[48];
        copy_status(demo, st, ev);
        ok = ok && status_of(demo).stopped == s.kind && eq(st, s.at) && eq(ev, s.event);
        until([] { return false; }, 60); // z-debugd 也要知道它停好了
        ok = host(Command::Continue, demo, "") == Ack::Ok && ok && until([&] { return in(demo, s.then) && !held(demo); }, 1000);
        ok = host(Command::ClearStop, demo, s.stop) == Ack::Ok && ok;
    }
    ok = ok && goes(demo, "work", "work") && goes(demo, "back", "idle"); // 停點真的拿掉了
    check("a service can be stopped at every kind of step and continued", ok && entry(demo).generation == gen);

    ok = host(Command::Continue, demo, "") == Ack::Running && host(Command::SetStop, dbg, "4idle") == Ack::Denied && host(Command::SetStop, demo, "9idle") == Ack::BadRequest && host(Command::Event, demo, "done") == Ack::BadRequest;
    ok = ok && host(Command::SetStop, demo, "4idle") == Ack::Ok;
    restart(demo); // 停點要留著：重啟後一進 idle 就停
    ok = ok && until([&] { return held(demo) && entry(demo).generation == gen + 1; }, 3000);
    until([] { return false; }, 60);
    ok = host(Command::ClearStop, demo, "") == Ack::Ok && ok && until([] { return !held(demo) && in(demo, "idle"); }, 1000) && entry(demo).generation == gen + 1; // 拿掉停點就放開，不是重啟
    check("stops stay when the service restarts, clearing them lets it go", ok);

    // 沒有人會叫它繼續了：z-debugd 死掉、卡住
    ok = host(Command::SetStop, demo, "1work") == Ack::Ok && host(Command::Event, demo, "work") == Ack::Ok && until([] { return held(demo); }, 1000);
    kill(dbg);
    ok = ok && until([&] { return entry(demo).generation == gen + 2 && in(demo, "idle"); }, 3000) && until([] { return life_in(dbg, "running"); }, 3000) && goes(demo, "work", "work") && goes(demo, "back", "idle");
    check("a stopped service is released when z-debugd dies", ok);
    until([] { return false; }, 100);
    ok = host(Command::SetStop, demo, "1work") == Ack::Ok && host(Command::Event, demo, "work") == Ack::Ok && until([] { return held(demo); }, 1000);
    call(base(dbg) + kThread, Method::Suspend);
    ok = ok && until([&] { return entry(demo).generation == gen + 3 && in(demo, "idle"); }, 5000) && until([] { return life_in(dbg, "running"); }, 3000) && goes(demo, "work", "work") && goes(demo, "back", "idle");
    restart(dbg); // 次數歸零
    check("a stopped service is released when z-debugd is stuck", ok && until([] { return life_in(dbg, "running"); }, 3000) && entry(demo).restarts > 0);
}

// 看板現在由 z-gfx 畫，而且跟得上；沒有畫面的機器：誰都不畫
bool gfx_draws() { return board_open() ? screen_in("lent") && !board_drawing() && in(gfx, "framebuffer") && status_of(gfx).progress == board_changes() : screen_in("none") && in(gfx, "headless"); }
void check_screen() {
    auto takes_over = [] { return until(gfx_draws, 3000); };
    check("the board is drawn by z-gfx, and only by z-gfx", takes_over());
    bool ok = true, seen = !board_open(); // seen：中間有一段是 z-init 自己畫
    uint32_t n = entry(gfx).restarts;
    kill(gfx);
    ok = until([&] { seen |= board_drawing(); return entry(gfx).restarts == n + 1 && gfx_draws(); }, 3000);
    check("z-init draws the board while z-gfx is restarted", ok && seen);
    if (board_open()) {
        restart(gfx);
        ok = takes_over();
        n = entry(gfx).restarts;
        if (dbg >= 0) { // 停著給人看的不算沒在畫
            life_event(gfx, "target.hold");
            say("[z-init] z-gfx is held, this line is not on the screen yet\n");
            ok = ok && life_in(gfx, "held") && !until([&] { return !screen_in("lent") || entry(gfx).restarts != n; }, 1500);
            life_event(gfx, "target.resume");
            ok = ok && takes_over() && entry(gfx).restarts == n;
        }
        call(base(gfx) + kThread, Method::Suspend);
        say("[z-init] z-gfx is stuck, this line is drawn after it is restarted\n");
        ok = ok && until([&] { return entry(gfx).restarts == n + 1 && gfx_draws(); }, 4000);
    }
    check("z-gfx is restarted when it stops drawing, but not when it is held", ok);
    for (int i = 0; i < 4 && entry(gfx).state != State::Abandoned; ++i) { const uint32_t r = entry(gfx).restarts; kill(gfx); until([&] { return entry(gfx).state == State::Abandoned || (entry(gfx).restarts != r && gfx_draws()); }, 3000); }
    ok = entry(gfx).state == State::Abandoned && (!board_open() || (screen_in("own") && board_drawing()));
    restart(gfx);
    check("without z-gfx z-init draws the board itself", ok && takes_over());
}

bool watch(int on, int off, const char* chosen) { return in(taiji, chosen) && in(on, "monitoring") && in(off, "training"); }
bool yang_watches() { return watch(yang, yin, "yang_monitors"); }
bool yin_watches() { return watch(yin, yang, "yin_monitors"); }
void check_ai() {
    check("exactly one AI is on watch, the other one trains", until(yang_watches, 3000));
    // 當掉的照常馬上重啟；值班的看現場頁，找不到辦法就回去值班
    restart(peer);
    bool ok = until([] { return in(peer, "together") || in(peer, "again"); }, 3000);
    uint32_t before = status_of(yang).transitions, n = scene().e[peer].faults;
    ok = ok && send_event(peer, "crash") && until([&] { return scene().e[peer].faults == n + 1 && status_of(yang).transitions >= before + 2 && yang_watches(); }, 3000);
    char last[8] = {};
    for (int i = 0; i < 7; ++i) last[i] = scene().e[peer].state[i];
    check("the AI on watch diagnoses a crash", ok && eq(last, "crash"));
    kill(yang);
    ok = until(yin_watches, 5000);
    check("when the AI on watch dies the other one takes over", ok);
    check("the AIs swap when asked", send_event(taiji, "swap") && until(yang_watches, 3000));

    // 服務編號 0 是「沒說」，99 沒有這支：都不能當成某一支。替 z-yang、z-debugd 寫進它們的通道（它們現在閒著，不會同時寫）
    {
        uint32_t made[kMaxServices];
        for (int i = 0; i < g_count; ++i) made[i] = entry(i).generation;
        const uint32_t t = status_of(yang).transitions;
        static constexpr uint8_t unnamed[] = {0, 99};
        ok = until([] { return in(yang, "monitoring"); }, 1000);
        for (uint8_t who : unnamed) {
            ok = ok && svc::push(from_service(yang), svc::RingOp::ToInit, svc::pack(msg::agent::propose{.service = who}), "agent.propose");
            if (dbg >= 0) ok = ok && svc::push(from_service(dbg), svc::RingOp::ToInit, svc::pack(msg::cmd::restart{.service = who}), "cmd.restart") && send_event(dbg, msg::service::gone{.service = who});
            ok = ok && send_event(yang, msg::service::fault{.service = who});
        }
        ok = ok && until([&] { return status_of(yang).transitions >= t + 4 && in(yang, "monitoring"); }, 3000) && !until([] { return !fix_in("idle"); }, 100);
        for (int i = 0; i < g_count; ++i) ok = ok && entry(i).generation == made[i];
        check("service number 0 means nobody", ok);
    }

    ok = true;
    table().tried = 0;
    if (g_services[demo].chart && status_of(demo).chart_from == 1) { // 開機檔有換過的圖：連續當掉就提案換回內建的
        ok = idle() && send_event(demo, "crash") && until([] { return status_of(demo).magic && in(demo, "idle") && status_of(demo).chart_from == 1; }, 3000) && send_event(demo, "crash") &&
             until([] { return fix_in("trial") && in(demo, "idle") && status_of(demo).chart_from == 0; }, 5000);
        const uint64_t mine = bit(demo); // 內建的也會當掉：退回原本那份，以後不再試
        ok = ok && send_event(demo, "crash") && until([&] { return fix_in("idle") && table().tried & mine && !(table().builtin & mine) && in(demo, "idle") && status_of(demo).chart_from == 1; }, 5000);
        ok = ok && send_event(demo, "crash") && !until([] { return fix_in("trial"); }, 500) && until([] { return in(demo, "idle"); }, 1000) && status_of(demo).chart_from == 1;
        restart(demo);
        ok = ok && idle();
    }
    check("a proposed chart is tried, and taken back when it does not help", ok);

    const int ais[] = {taiji, yang, yin};
    for (int id : ais) life_stop(id, false);
    ok = !until([] { return false; }, 20) && crash("crash") && goes(demo, "serve", "caught") && goes(demo, "back", "idle") && (gfx < 0 || until(gfx_draws, 1000));
    restart(demo);
    for (int id : ais) life_start(id, 0, 0);
    check("everything goes on without the AIs", ok && idle() && until(yang_watches, 3000));
}

// 除錯工具換狀態圖：讀不懂、名稱不同、少了程式要的 state（crash）的不收，舊的照跑；好的換上去、重啟，再當掉也還是用它
void check_reload() {
    uint64_t at = 0, len = 0, phys = 0;
    const Service& s = g_services[peer];
    bool ok = main_chart({file_data(s.elf), s.elf->size}, &at, &len) && len < 16000;
    static char text[16384];
    memcpy(text, file_data(s.elf) + at, size_t(len));
    const uint32_t gen = entry(peer).generation, size = uint32_t(len);
    auto swap = [&]<size_t N>(const char (&t)[N]) { return reload_chart(peer, t, N - 1, &phys); };
    ok = ok && !reload_chart(peer, text, size / 2, &phys) && !swap("<scxml name=\"other\" initial=\"a\"><state id=\"a\"/></scxml>") && !swap("<scxml name=\"z-peer\" initial=\"here\"><state id=\"here\"/></scxml>") && entry(peer).generation == gen && status_of(peer).chart_from == 0;
    ok = ok && reload_chart(peer, text, size, &phys) && phys && until([] { return in(peer, "together"); }, 3000) && status_of(peer).chart_from == 1 && has_chart(peer);
    table().tried = table().tried | bit(peer); // 新的圖不算試過：先不要讓 AI 換回內建的
    ok = ok && send_event(peer, "crash") && until([&] { return entry(peer).generation == gen + 2 && in(peer, "together"); }, 3000) && status_of(peer).chart_from == 1;
    table().live[peer] = 0;
    restart(peer);
    check("a new statechart is checked, swapped in, and kept", ok && until([] { return in(peer, "together"); }, 3000) && status_of(peer).chart_from == 0);
}

// 找裝置：重找一次不會多出來；每一個都停得下來、也打得開（有驅動在用的不碰）
void check_devices() {
    const int devd = find_service("z-devd");
    if (devd < 0) return;
    bool ok = until([] { return devices_finished(); }, 10000);
    const uint32_t found = device_count();
    const uint32_t times = device_rounds();
    restart(devd);
    ok = ok && until([&] { return device_rounds() > times && in(find_service("z-devd"), "idle"); }, 10000) && device_count() == found;
    for (uint32_t i = 0; ok && i < found; ++i) {
        if (device_owner(i) >= 0) continue; // 驅動正在用
        const auto& d = device_at(i);
        const char* why = "";
        ok = device_steps(d.stop, d.stops, &why) && device_steps(d.start, d.starts, &why) && device_steps(d.stop, d.stops, &why);
        if (!ok) Line().s("[z-init] ").s(d.kind).s(": ").s(why).end();
    }
    check("devices are found once, and every one of them can be stopped", ok);
}

// 清單上開機就要啟動的都起來了（清單放滿 64 支時也一樣）
void check_everyone() {
    const auto up = [] { for (int i = 0; i < g_count; ++i) if (!g_services[i].on_invoke && g_services[i].elf && !life_in(i, "running")) return i; return -1; };
    const bool ok = until([&] { return up() < 0; }, 10000);
    if (!ok) Line().s("[z-init] ").s(g_services[up()].name).s(" is not running").end();
    check("every service in the list is running", ok);
}

// 執行中加入、移除服務（階段二 §4.5）：z-extra 的檔案在開機檔裡，但不在清單上
int extra() { return find_service("z-extra"); }
bool hand_over() { // 和 z-shell 一樣，一段一段交
    const FileInfo* f = find_file("services/z-extra.elf");
    if (!f) return false;
    const char* why = nullptr;
    for (uint64_t at = 0; !why && at < f->size; at += 3000) why = stage('e', uint32_t(at), reinterpret_cast<const char*>(file_data(f)) + at, uint32_t(f->size - at < 3000 ? f->size - at : 3000));
    return !why;
}
template <class F> bool adding(F&& done, uint64_t limit = 6000) { return until([&] { add_tick(); return done(); }, limit); } // 平常每 100 ms 才看一次
bool add_extra() { return hand_over() && (staged_agree(), add_begin()) && adding([] { return extra() >= 0 && in(extra(), "idle"); }); }
bool gone() { return extra() < 0 && add_in("idle"); }
bool drop_extra() { return extra() >= 0 && remove_begin(extra()) && adding(gone); }
bool talks() { // 和原本就在跑的：z-peer（event）、z-fsd（它請求別人）、z-demo（別人請求它）
    const int id = extra();
    return id >= 0 && goes(id, "count", "heard") && goes(id, "back", "idle") && goes(id, "look", "heard") && goes(id, "back", "idle") && goes(demo, "ask", "caught") && goes(demo, "back", "idle");
}
bool full() { Service s; Grants g; return hand_over() && add_problem(s, g) && extra() < 0 && g_count == kMaxServices; } // 清單放滿 64 支的那種測試：只要拒絕就對
struct Calm { // 別的服務都沒有重啟過
    uint32_t made[kMaxServices];
    Calm() { for (int i = 0; i < kMaxServices; ++i) made[i] = i < g_count ? entry(i).generation : 0; }
    bool still(int but = -1) const { for (int i = 0; i < g_count; ++i) if (g_services[i].name[0] && i != but && i != extra() && entry(i).generation != made[i]) return false; return true; }
};
void check_adding() {
    const bool no = full();
    const Calm calm;
    table().fix_ms = 100;
    bool ok = no || (add_extra() && talks() && adding([] { return add_in("idle"); }) && is_added(extra()) && calm.still());
    { // 已經有了就不再加；當掉照常重啟，往來照常；重啟過的服務也找得到它
        Service s;
        Grants g;
        ok = ok && (no || (hand_over() && add_problem(s, g)));
        const int id = extra();
        ok = ok && (no || (send_event(id, "crash") && until([&] { return entry(id).restarts == 1 && in(id, "idle"); }, 3000) && talks() && calm.still()));
        restart(demo);
        ok = ok && idle() && (no || talks());
        if (in(peer, "alone") || in(peer, "again")) ok = ok && until([] { return in(peer, "again"); }, 3000) && goes(peer, "settle", "together");
    }
    check("a service that is not in the list is added while running and talks to the others", ok);
    if (!no) { // 記憶體裡的檔案變了（SHA-256 不同）：不啟動；恢復了就可以
        const int id = extra();
        auto* file = const_cast<uint8_t*>(file_data(g_services[id].elf));
        file[g_services[id].elf->size / 2] ^= 1;
        restart(id);
        ok = life_in(id, "gave_up") && entry(id).state == State::Refused;
        file[g_services[id].elf->size / 2] ^= 1;
        restart(id);
        ok = ok && until([&] { return in(id, "idle"); }, 3000) && talks();
    }
    check("a file that was changed in memory is not started", ok);
    ok = no || (drop_extra() && calm.still(demo) && !neighbors(g_count - 1) && send_event(demo, "ask") && !until([] { return in(demo, "caught"); }, 50) && idle());
    ok = ok && goes(demo, "serve", "caught") && goes(demo, "back", "idle");
    check("removing it leaves everything as it was", ok);

    const int n = stress() ? 1000 : 20;
    const uint32_t made = objects_made(), slots = g_own.next, pages = service_pages(peer);
    const Calm again;
    int i = 0;
    g_quiet = true;
    table().fix_ms = 1;
    for (; !no && i < n; ++i)
        if (!add_extra() || (i % 10 == 0 && !talks()) || !drop_extra()) break;
    g_quiet = false;
    if (!no) Line().s("[z-init] added and removed z-extra ").d(uint64_t(i)).s(" times").end();
    check("adding and removing over and over takes no more memory", no || (i == n && objects_made() == made && g_own.next == slots && service_pages(peer) == pages && again.still()));

    table().fix_ms = 0;
    ok = no || add_extra();
    for (i = 0; !no && ok && i < 3; ++i) {
        const int id = extra();
        const uint32_t r = entry(id).restarts;
        ok = send_event(id, "crash") && adding([&] { return extra() < 0 || (entry(id).restarts == r + 1 && in(id, "idle")); }) && (i == 2) == (extra() < 0 || add_in("detaching"));
    }
    check("one that keeps crashing is removed by itself, the others go on", ok && (no || (adding(gone) && add_failed() && again.still())) && goes(demo, "serve", "caught") && goes(demo, "back", "idle"));
}

void run_services() {
    table().tried = ~0ull; // 前面故意弄壞很多次：先不要讓 AI 換圖，check_ai 才開
    check("a service runs its own statechart in its own address space", idle() && status_of(demo).configuration == 2);
    bool ok = true;
    for (int i = 0; i < 5; ++i) ok = ok && goes(demo, "work", "work") && goes(demo, "back", "idle");
    check("events drive the statechart", ok && status_of(demo).events >= 10 && entry(demo).restarts == 0);
    {
        const char* note = status_of(demo).note;
        Line l;
        l.s("[z-init] z-demo chart: ").s(status_of(demo).chart_from ? "replaced by services/z-demo.scxml" : "built-in");
        if (note[0]) l.s(" (").s(note).s(")");
        l.end();
        check("the statechart comes from the boot files or is built in", g_services[demo].chart ? (status_of(demo).chart_from == 1) != (note[0] != 0) : !status_of(demo).chart_from);
    }
    ok = crash("crash");
    check("a crash is located and the service restarted", ok && abi::FaultKind(g_last.kind) == abi::FaultKind::Page && g_last.access == 2 && g_last.addr == 0 && eq(g_last.where, "demo.crash") &&
                                                               eq(g_last.state, "crash") && eq(g_last.event, "crash"));
    ok = crash("poke");
    check("nobody can write the shared interpreter", ok && g_last.access == 2 && g_last.addr == scxml::kSharedBase + 0x100 && eq(g_last.where, "demo.poke") && goes(demo, "work", "work") && goes(demo, "back", "idle"));
    ok = crash("crash") && send_event(demo, "crash") && until([] { return entry(demo).state == State::Abandoned; }, 3000);
    restart(demo);
    check("four faults in a row and it is given up, until told otherwise", ok && idle());

    check("z-init runs on its own statecharts", role_in("supervise") && life_in(demo, "running") && life_in(echo, "off"));

    const int n = stress() ? 1000 : 50;
    int i = 0;
    g_quiet = true;
    set_tick(1000);
    for (; i < n; ++i) {
        restart(demo);
        if (!until([] { return entry(demo).state == State::Running; }, 3000)) break;
    }
    g_quiet = false;
    Line().s("[z-init] restarted z-demo ").d(uint64_t(i)).s(" times").end();
    ok = i == n && idle();
    if (stress()) { // 啟動後一直不說準備好：5 秒後當成故障，重來一次就好了（要等，所以平常不做）
        restart(demo);
        call(base(demo) + kThread, Method::Suspend);
        const uint32_t before = entry(demo).restarts;
        ok = ok && !until([&] { return entry(demo).restarts != before; }, 4000) && until([&] { return entry(demo).restarts == before + 1; }, 3000) && idle();
    }
    check("restarting reuses the same memory", ok);

    // <invoke>
    ok = goes(demo, "use", "online") && entry(echo).state == State::Running && entry(echo).owner == demo + 1 && goes(demo, "talk", "answered") && goes(demo, "back", "idle") &&
         until([] { return entry(echo).state == State::Off; }, 1000);
    ok = ok && goes(demo, "use", "online") && goes(demo, "finish", "work") && entry(echo).state == State::Off && goes(demo, "back", "idle");
    check("invoke starts a service, leaving stops it, finishing reports back", ok);
    ok = goes(demo, "sub", "sub") && send_event(demo, "step") && goes(demo, "step", "work") && goes(demo, "back", "idle");
    check("invoke runs a statechart inside the same program", ok);
    ok = goes(demo, "bad", "refused") && entry(old).state == State::Refused && goes(demo, "back", "idle");
    check("a service built for another interpreter is refused", ok);
    g_quiet = true;
    for (i = 0; i < n; ++i)
        if (!goes(demo, "use", "online") || !goes(demo, "back", "idle")) break;
    g_quiet = false;
    Line().s("[z-init] invoked z-echo ").d(uint64_t(i)).s(" times").end();
    ok = i == n && goes(demo, "use", "online");
    restart(demo); // 叫它起來的那一方沒了
    check("an invoked service does not outlive its owner", ok && entry(echo).state == State::Off && idle());
    { // 上一代留在通道裡的：不能當成下一代送的，下一代也收不到
        ok = svc::push(from_service(demo), svc::RingOp::Invoke, svc::number(5), "z-echo") && svc::push(to_service(demo), svc::RingOp::Event, {}, "work");
        life_stop(demo, false);
        ok = ok && life_in(demo, "off") && from_service(demo).tail == from_service(demo).head && to_service(demo).tail == to_service(demo).head;
        life_start(demo, 0, 0);
        check("nothing left by a dead service reaches anyone", ok && idle() && !until([] { return entry(echo).state != State::Off || in(demo, "work"); }, 50) && idle());
    }

    // 服務之間直接的通道：不經過 z-init
    ok = until([] { return in(peer, "again") || in(peer, "together"); }, 1000) && idle(); // 前面一直重啟 z-demo，它都看在眼裡
    for (i = 0; ok && i < 5; ++i) ok = goes(demo, "serve", "caught") && goes(demo, "back", "idle");
    ok = ok && goes(demo, "count", "caught") && goes(demo, "back", "idle");
    check("two services send events to each other directly", ok);
    ok = goes(demo, "stranger", "caught") && goes(demo, "back", "idle") && goes(demo, "flood", "caught") && goes(demo, "back", "idle") && goes(demo, "serve", "caught") && goes(demo, "back", "idle");
    check("only listed services can be reached, and a full channel does not block", ok);
    if (in(peer, "again")) goes(peer, "settle", "together");
    ok = in(peer, "together") && crash("crash") && until([] { return in(peer, "again"); }, 1000) && goes(peer, "settle", "together") && goes(demo, "serve", "caught") && goes(demo, "back", "idle");
    ok = ok && goes(demo, "watch", "watching") && send_event(peer, "crash") && until([] { return in(demo, "found") && in(peer, "together"); }, 3000) && goes(demo, "back", "idle") &&
         goes(demo, "serve", "caught") && goes(demo, "back", "idle");
    check("when one dies the other is told, and the channel still works", ok);
    {
        const uint32_t broken = g_broken, d = entry(demo).restarts, p = entry(peer).restarts;
        ok = goes(demo, "watch", "watching") && send_event(peer, "spoof") && !until([] { return !in(demo, "watching") && !status_of(demo).event[0]; }, 50) && goes(demo, "back", "idle");
        ok = ok && send_event(peer, "scribble") && in(demo, "idle") && until([&] { return in(peer, "together"); }, 1000);
        until([] { return false; }, 5); // 讓 z-peer 寫完
        ok = ok && send_event(demo, "ping") && until([&] { return g_broken == broken + 1; }, 1000) && goes(demo, "serve", "caught") && goes(demo, "back", "idle");
        check("a corrupted channel or a forged notice does not hurt the other side", ok && entry(demo).restarts == d && entry(peer).restarts == p);
    }
    check("the result of an action is handled before the events already waiting", goes(demo, "order", "caught") && goes(demo, "back", "idle"));
    ok = in(peer, "together") && goes(demo, "guard", "guarded_first") && send_event(peer, "forge") && until([] { return in(demo, "caught") || in(demo, "fooled"); }, 1000) && in(demo, "caught") && goes(demo, "back", "idle");
    check("nobody can forge the result of another service", ok);
    { // 只靠動作結果就能繞的圈：starting（error）→ stopping（done）→ starting，要由次數擋下來
        const uint32_t d = entry(demo).generation;
        table().unbuildable = uint32_t(peer) + 1;
        restart(peer);
        ok = life_in(peer, "gave_up") && entry(peer).state == State::Abandoned && role_in("supervise") && entry(demo).generation == d && goes(demo, "work", "work") && goes(demo, "back", "idle");
        table().unbuildable = 0;
        restart(peer);
        check("a service that can never start is given up, the others go on", ok && until([] { return in(peer, "together"); }, 3000) && entry(demo).generation == d);
    }
    life_stop(peer, false); // after="z-demo"：z-demo 沒在跑就等
    for (i = 0; i < 4; ++i) { const uint32_t n = entry(demo).restarts; send_event(demo, "crash"); until([&] { return entry(demo).restarts != n || entry(demo).state == State::Abandoned; }, 3000); }
    until([] { return entry(demo).state == State::Abandoned; }, 3000);
    life_start(peer, 0, 0);
    ok = life_in(demo, "gave_up") && life_in(peer, "waiting");
    restart(demo);
    check("a service waits for the ones it comes after", ok && idle() && until([] { return in(peer, "together"); }, 3000));

    if (dbg >= 0) { // 沒有序列埠可交的機器（RISC-V 的 SBI），從頭到尾都是核心在印
        const uint32_t has = g_info->console_kind ? 1 : 0;
        auto printing = [&] { return entry(dbg).state == State::Running && klog().taken == has && klog().printed == klog().count; };
        const uint32_t d = entry(demo).generation, p = entry(peer).generation;
        ok = until(printing, 3000);
        kill(dbg);
        ok = ok && until([&] { return entry(dbg).restarts == 1 && printing(); }, 3000);
        check("z-debugd prints the log, and comes back when killed", ok);
        if (has) { // 沒死，只是卡住：落後太多核心先補印，z-init 再把它重啟
            ok = until([&] { return klog().printed == klog().count; }, 1000);
            call(base(dbg) + kThread, Method::Suspend);
            const uint32_t half = klog().size / 2, n = klog().count;
            klog().printed = n - half - 1; // 假裝有這麼多沒印（真的印這麼多，日誌就不能看了）
            Msg m;
            raw(Op::DebugPutc, 0, m);
            ok = ok && klog().printed == n - half;
            klog().printed = n;
            say("\n[z-init] z-debugd is suspended, this line has to wait\n");
            ok = ok && klog().printed == n && until([&] { return entry(dbg).restarts == 2 && printing(); }, 4000);
            restart(dbg); // 次數歸零
            ok = ok && until(printing, 3000);
        }
        check("z-debugd is restarted when it is stuck", ok);
        for (i = 0; i < 4 && entry(dbg).state != State::Abandoned; ++i) { const uint32_t n = entry(dbg).restarts; kill(dbg); until([&] { return entry(dbg).state == State::Abandoned || (entry(dbg).restarts != n && printing()); }, 3000); }
        ok = entry(dbg).state == State::Abandoned && !klog().taken && klog().printed == klog().count && goes(demo, "serve", "caught") && goes(demo, "back", "idle");
        restart(dbg);
        check("everything goes on without z-debugd, the kernel prints the log", ok && until(printing, 3000) && entry(demo).generation == d && entry(peer).generation == p);
    }

    if (dbg >= 0) check_stops();
    check_reload();
    if (gfx >= 0) check_screen();
    check_everyone();
    check_adding();
    check_devices();
    if (taiji >= 0 && yang >= 0 && yin >= 0) check_ai();
    table().tried = 0;
}

// 主的死掉再接手：沒被動到的服務不能重啟
void expect_takeover(uint32_t phase, uint32_t inject) {
    table().expect = entry(demo).generation;
    table().peer_was = entry(peer).generation;
    table().mark = table().takeovers;
    table().phase = phase;
    svc::fence();
    table().inject = inject;
    until([] { return false; }, 5000); // 正常的話回不來
    table().inject = 0;
    check("the standby takes over", false);
}
bool undisturbed() {
    return table().takeovers == table().mark + 1 && entry(demo).generation == table().expect && !table().quarantined &&
           (gfx < 0 || (table().screen == (board_open() ? entry(gfx).generation : 0) && !board_drawing())) && in(demo, "idle") && goes(demo, "work", "work") && goes(demo, "back", "idle");
}

// z-fix 做到一半主的死掉：下一隻要接著做完。用 z-peer，先給它一張「換過的圖」（其實和內建的一樣）
bool peer_runs(uint32_t from) { return (in(peer, "together") || in(peer, "again")) && status_of(peer).chart_from == from; }
bool give_chart() {
    uint64_t at = 0, len = 0;
    const Service& s = g_services[peer];
    return main_chart({file_data(s.elf), s.elf->size}, &at, &len) && reload_chart(peer, reinterpret_cast<const char*>(file_data(s.elf)) + at, uint32_t(len), nullptr) && until([] { return peer_runs(1); }, 3000);
}
void expect_fix_death(uint32_t phase, FixStep step) {
    table().mark = table().takeovers;
    table().phase = phase;
    table().fix_poison = uint32_t(step);
}

void expect_add_death(uint32_t phase, uint32_t step) { // step：add.cpp 的 Step
    table().mark = table().takeovers;
    table().expect = entry(demo).generation;
    table().peer_was = entry(peer).generation;
    table().phase = phase;
    table().add_poison = full() ? 0 : step;
}
bool after_death() { return table().takeovers == table().mark + 1 && !table().quarantined && entry(demo).generation == table().expect && entry(peer).generation == table().peer_was; }

void run_storm() { // 一直做事，做到一半隨時會死
    g_quiet = true;
    set_tick(1000);
    while (table().storm_left) {
        if (entry(demo).state != State::Running) restart(demo);
        if (idle(200) && goes(demo, "use", "online", 200)) goes(demo, "back", "idle", 200);
        restart(demo);
        step();
    }
    g_quiet = false;
}

[[noreturn]] void finish_all() {
    table().phase = kDone;
    say(failures() ? "[z-init] FAILED\n" : "[z-init] all ok\n");
    set_tick(100000);
    board_draw();
    for (;;) step();
}
} // namespace

void accept() {
    demo = find_service("z-demo");
    echo = find_service("z-echo");
    old = find_service("z-old");
    peer = find_service("z-peer");
    dbg = find_service("z-debugd");
    gfx = find_service("z-gfx");
    taiji = find_service("z-taiji");
    yang = find_service("z-yang");
    yin = find_service("z-yin");
    const uint32_t phase = table().phase;
    if (phase >= kDone) return;
    if (demo < 0 || echo < 0 || old < 0 || peer < 0 || !g_services[peer].elf || !g_services[demo].elf || !g_services[echo].elf || !g_services[old].elf) {
        say("[z-init] no test services, skipping their checks\n");
        finish_all();
    }
    set_tick(1000);
    switch (phase) {
    case kStart:
        if (table().takeovers) { check("z-init survives its own checks", false); finish_all(); }
        run_services();
        if (!find_file("z-init.elf")) finish_all();
        expect_takeover(kFaulted, kInjectFault);
        finish_all();
    case kFaulted:
        check("the standby takes over when z-init faults, services keep running", undisturbed());
        { // 備的死掉：重建一隻。新的那隻要一樣醒得來，所以接著馬上考它「主的卡住」
            const uint64_t beats = table().beat[1 - g_me];
            derail(1 - g_me, kNowhere);
            const uint32_t before = table().takeovers;
            check("a dead standby is replaced", until([&] { return table().rebuilt && table().beat[1 - g_me] > beats + 1; }, 5000) && table().takeovers == before);
        }
        expect_takeover(kStuck, kInjectSpin);
        finish_all();
    case kStuck:
        check("the standby takes over when z-init is stuck, services keep running", undisturbed());
        // 一支每次啟動都害死 z-init 的服務：第二次就不再碰它
        table().mark = table().takeovers;
        table().phase = kPoison;
        table().poison = uint32_t(demo) + 1;
        restart(demo);
        check("the poisoned service kills z-init", false);
        finish_all();
    case kPoison: {
        if (table().takeovers == table().mark + 1) { check("the poisoned service is tried once more", false); finish_all(); } // 重建時應該又死一次
        const bool ok = table().takeovers == table().mark + 2 && entry(demo).state == State::Abandoned;
        table().poison = 0;
        restart(demo);
        check("a service that keeps killing z-init is given up", ok && idle());
        expect_takeover(kDamaged, kInjectDamage);
        finish_all();
    }
    case kDamaged:
        check("a damaged table entry isolates only that service", table().takeovers == table().mark + 1 && table().quarantined == 1 && idle() && goes(demo, "use", "online") && goes(demo, "back", "idle"));
        check("z-peer gets another chart", give_chart());
        expect_fix_death(kFixSwitch, FixStep::Switching);
        fix_propose(-1, peer);
        check("z-init dies while switching the chart", false);
        finish_all();
    case kFixSwitch: { // 換圖中：重做一次。新的圖是壞的，要退回——退到一半又死
        const bool ok = table().takeovers == table().mark + 1 && until([] { return fix_in("trial") && peer_runs(0); }, 3000);
        check("the next z-init finishes switching the chart", ok);
        expect_fix_death(kFixUndo, FixStep::Undoing);
        send_event(peer, "crash");
        until([] { return false; }, 5000);
        check("z-init dies while taking the chart back", false);
        finish_all();
    }
    case kFixUndo: { // 退回中：重做一次，記住這份不行
        const bool ok = table().takeovers == table().mark + 1 && until([] { return fix_in("idle") && peer_runs(1); }, 3000) && table().tried >> peer & 1 && !(table().builtin >> peer & 1);
        check("the next z-init finishes taking the chart back", ok);
        table().tried = table().tried & ~(bit(peer));
        table().fix_ms = stress() ? 0 : 1500;
        expect_fix_death(kFixTry, FixStep::Trying);
        fix_propose(-1, peer);
        check("z-init dies during the trial", false);
        finish_all();
    }
    case kFixTry: { // 試用中：不再重啟它，時間從頭算；好的圖試滿才留著
        const uint32_t gen = table().fix_generation;
        bool ok = table().takeovers == table().mark + 1 && fix_in("trial") && until([] { return peer_runs(0); }, 3000) && entry(peer).generation == gen;
        ok = ok && !until([] { return !fix_in("trial"); }, stress() ? 25000 : 1000) && until([] { return fix_in("idle"); }, stress() ? 10000 : 2000) && table().builtin >> peer & 1 && entry(peer).generation == gen;
        check("the next z-init goes on with the trial and keeps a good chart", ok);
        table().fix_ms = 0;
        table().live[peer] = 0;
        table().builtin = table().builtin & ~(bit(peer));
        restart(peer);
        check("somebody who is not the administrator cannot give orders", until([] { return in(peer, "again") || in(peer, "together") || in(peer, "first"); }, 3000) && goes(demo, "guest", "caught") && goes(demo, "back", "idle"));
        expect_takeover(kJobTaken, note_restart(peer) ? kInjectFault : 0); // 記下工作、還沒動手就死
        finish_all();
    }
    case kJobTaken: {
        const uint32_t gen = entry(peer).generation;
        const bool ok = table().takeovers == table().mark + 1 && until([&] { return !jobs_active(); }, 5000) && entry(peer).generation > table().peer_was && until([&] { return entry(peer).state == State::Running; }, 3000) && gen;
        check("the next z-init does the work the last one had promised", ok);
        expect_add_death(kAddPrepare, 1); // 裝到一半主的死掉
        if (!full()) add_extra();
        [[fallthrough]];
    }
    case kAddPrepare: {
        const bool no = full();
        check("half added when z-init dies: it is taken out", no || (after_death() && adding(gone)));
        expect_add_death(kAddTry, 2);
        if (!no) add_extra();
        [[fallthrough]];
    }
    case kAddTry: {
        const bool no = full();
        check("z-init dies during its trial: the next one goes on", no || (after_death() && add_in("trial") && adding([] { return in(extra(), "idle"); }) && talks()));
        expect_add_death(kAddRemove, 4);
        if (!no) drop_extra();
        [[fallthrough]];
    }
    case kAddRemove: {
        const bool no = full();
        check("half removed when z-init dies: the next one finishes", no || (after_death() && adding(gone) && goes(demo, "serve", "caught") && goes(demo, "back", "idle")));
        table().add_poison = 0;
        table().mark = table().takeovers;
        table().phase = kStorm;
        table().storm_left = stress() ? 300 : 20;
        [[fallthrough]];
    }
    case kStorm: {
        run_storm();
        restart(demo);
        Line().s("[z-init] killed at a random point ").d(table().takeovers - table().mark).s(" times").end();
        if (gfx >= 0) check("after all that exactly one side draws the board", until(gfx_draws, 3000));
        check("z-init can die anywhere", idle() && table().takeovers - table().mark == (stress() ? 300u : 20u) && goes(demo, "use", "online") && goes(demo, "talk", "answered") && goes(demo, "back", "idle") &&
                                              entry(echo).state == State::Off);
        finish_all();
    }
    default: finish_all();
    }
}

// 備的每次醒來。它比主的優先，所以主的正停在任意一條指令上
bool standby_hook() {
    Table& t = table();
    t.seed = t.seed * 1103515245u + 12345u + uint32_t(now());
    uint32_t what = t.inject;
    if (t.phase == kDone && find_file("services/die")) what = kInjectBoth; // 測試情境：兩隻都死，核心要知道
    if (!what && t.storm_left) { t.storm_left = t.storm_left - 1; what = t.seed >> 16 & 7 ? kInjectFault : kInjectDamage; }
    if (!what) return false;
    t.inject = 0;
    call(kInstance[1 - g_me].thread, Method::Suspend);
    if (what == kInjectDamage) reinterpret_cast<volatile uint8_t*>(&t.e[find_service("z-demo")])[t.seed >> 8 & 15] ^= uint8_t(1u << (t.seed >> 20 & 7));
    derail(1 - g_me, what == kInjectSpin ? reinterpret_cast<uint64_t>(&zi_spin) : kNowhere);
    if (what == kInjectBoth) *reinterpret_cast<volatile int*>(g_info->magic - abi::kInitInfoMagic) = 1;
    return true;
}

} // namespace zeton::zi
