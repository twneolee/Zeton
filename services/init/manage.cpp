// Zeton z-init — 管理端點（階段二 §7）：z-shell 的命令在這裡檢查、執行
//
// 是誰看 badge（哪支服務 → services.xml 的 <manage user>），不看對方說什麼。z-shell 只負責問和印，它壞了也不會多拿到權限。
// Call 當場就回覆：要做一陣子的只記成工作（Table::job），之後 manage_tick 才做，對方用 Job 來問。
#include "init.h"
#include <zeton/flight.h>
#include <zeton/words.h>

namespace zeton::zi {

namespace {
using svc::ManageOp, svc::ManageResult;
#if defined(ZETON_RELEASE)
constexpr bool kDev = false;
#else
constexpr bool kDev = true;
#endif
struct Rule { ManageOp op; const char* name; bool admin, dev, target; }; // admin：只有管理者；dev：只有開發版；target：要指定一支服務
constexpr Rule kRules[] = {
    {ManageOp::Ps, "ps", false, false, false},     {ManageOp::State, "state", false, false, true}, {ManageOp::Send, "send", true, true, true},
    {ManageOp::Kill, "kill", true, true, true},    {ManageOp::Restart, "restart", true, false, true}, {ManageOp::Gdb, "gdb", true, true, true},
    {ManageOp::Log, "log", true, false, false},    {ManageOp::Job, "job", false, false, false},    {ManageOp::Cancel, "cancel", false, false, false},
    {ManageOp::Devices, "dev", false, false, false}, {ManageOp::Chart, "chart", true, false, false},
    {ManageOp::Stage, "stage", true, false, true}, {ManageOp::Reload, "reload", true, false, true}, {ManageOp::Update, "update", true, true, true}, {ManageOp::Rollback, "rollback", true, true, true},
    {ManageOp::Add, "add", true, true, false}, {ManageOp::Remove, "remove", true, true, true},
};
constexpr int kInit = kMaxServices;  // kill z-init：不是服務，但測試要弄得死
bool g_die = false;                  // 回覆以後再死

struct Text {                        // 寫進對方看得到的那一頁
    char* p;
    uint32_t cap, n = 0;
    Text& c(char ch) { if (n < cap) p[n++] = ch; return *this; }
    Text& s(const char* t) { while (*t) c(*t++); return *this; }
    Text& d(uint64_t v) { char t[21]; int i = 20; t[i] = 0; do t[--i] = char('0' + v % 10); while (v /= 10); return s(t + i); }
    Text& typed(const char* t) {     // 使用者打的：中文照印，不成字的和控制碼換成 ?
        words::Utf8 u;
        for (; *t; ++t) {
            const uint32_t code = u.take(uint8_t(*t));
            if (code == words::Utf8::kMore) continue;
            if (code < ' ' || code == 127 || code == words::Utf8::kBad) c('?');
            else s(u.b);
        }
        return *this;
    }
    Text& safe(const volatile char* t, uint32_t max) { for (uint32_t i = 0; i < max && t[i]; ++i) c(t[i] >= ' ' && t[i] < 127 ? t[i] : '?'); return *this; }
};
struct Row {                         // 對齊欄位
    Text& t;
    uint32_t from;
    explicit Row(Text& x) : t(x), from(x.n) {}
    Row& pad(uint32_t col) { while (t.n < t.cap && t.n - from < col) t.c(' '); return *this; }
};
const char* doing(uint8_t op) { return ManageOp(op) == ManageOp::Update ? "換版 " : ManageOp(op) == ManageOp::Rollback ? "退回舊版 " : ManageOp(op) == ManageOp::Add ? "加入 " : ManageOp(op) == ManageOp::Remove ? "移除 " : "重新啟動 "; }
constexpr uint8_t kNew = 255;         // Job::target：還沒有編號的新服務
bool about_add(const Job& j) { return ManageOp(j.op) == ManageOp::Add || ManageOp(j.op) == ManageOp::Remove; } // 這兩種一次只做一個，名稱問 z-add
const char* user_name(uint8_t u) { return u == kAdmin ? "admin" : u == kGuest ? "guest" : "?"; }
const char* name_of(int id) { return id == kInit ? "z-init" : g_services[id].name; }
bool active(const Job& j) { return j.step == JobStep::Noted || j.step == JobStep::Acting; }
bool sane(const Job& j) { return j.id && j.step <= JobStep::Failed && (j.target < g_count || (j.target == kNew && ManageOp(j.op) == ManageOp::Add)); }
const char* job_name(const Job& j) { return about_add(j) ? add_name() : g_services[j.target].name; }

void ps(Text& t, uint8_t user) {
    t.s("服務            編號 狀況       優先  重啟  記憶體  state\n");
    for (int id = 0; id < g_count; ++id) {
        if (!g_services[id].name[0]) continue; // 移除以後的空位
        const Entry& e = table().e[id];
        const bool on = e.state == State::Running || e.state == State::Held;
        char state[64], event[48];
        copy_status(id, state, event);
        Row r(t);
        t.s(g_services[id].name); r.pad(16);
        t.d(svc::number_of_index(uint32_t(id))); r.pad(21);
        t.s(life_state(id)); r.pad(32);
        t.d(g_services[id].priority); r.pad(38);
        t.d(e.restarts); r.pad(44);
        t.d(on ? service_pages(id) * 4 : 0).s("K"); r.pad(52);
        t.s(on ? state : "-").c('\n');
    }
    for (const Job& j : table().job) {
        if (!sane(j) || !active(j)) continue;
        if (j.user != user && user != kAdmin) t.s("（").s(job_name(j)).s(" 有人在用）\n");
        else t.s("工作 ").d(j.id).s("：正在").s(doing(j.op)).s(job_name(j)).s("（").s(user_name(j.user)).s(" 下的）\n");
    }
}
void show_state(Text& t, int id) {
    const svc::Status& st = status_of(id);
    char state[64], event[48], last[48];
    copy_status(id, state, event);
    for (int i = 0; i < 48; ++i) { const char c = static_cast<const volatile char*>(st.last)[i]; last[i] = c >= ' ' && c < 127 ? c : 0; }
    last[47] = 0;
    t.s(g_services[id].name).s("：").s(life_state(id)).s("，在 ").s(state[0] ? state : "-").s("，上一個 event 是 ").s(last[0] ? last : "-").s(st.chart_from ? "，用換過的圖" : "，用內建的圖");
    t.s("，第 ").d(table().e[id].generation).s(" 代\n");
    // 最近 20 筆：event（帶的內容）、進入了哪個 state
    for (uint32_t i = 0; i < svc::kFlightPages; ++i) if (!map(g_own, kFlight + uint32_t(id) * svc::kFlightPages + i, kFlightVa + i * kPage, R)) return;
    const auto& f = *reinterpret_cast<const svc::Flight*>(kFlightVa);
    static svc::FlightEntry last20[20];
    uint32_t n = 0;
    uint64_t at = svc::flight_back(f, 2048);
    for (svc::FlightEntry e; svc::flight_next(f, at, e) == svc::FlightNext::Ok;) {
        const auto type = scxml::Trace(e.r.type);
        if (e.r.type == svc::kFlightStart || type == scxml::Trace::Event || type == scxml::Trace::Enter || type == scxml::Trace::Error) last20[n++ % 20] = e;
    }
    for (uint32_t i = 0; i < svc::kFlightPages; ++i) call(g_own.space, Method::Unmap, kFlight + uint32_t(id) * svc::kFlightPages + i);
    for (uint32_t i = n > 20 ? n - 20 : 0; i < n; ++i) {
        const auto& e = last20[i % 20];
        const auto type = scxml::Trace(e.r.type);
        t.s(e.r.chart ? "    " : "  ");
        if (e.r.type == svc::kFlightStart) { t.s("（啟動）\n"); continue; }
        t.s(type == scxml::Trace::Event ? "! " : type == scxml::Trace::Error ? "錯誤 " : "> ").safe(e.name, 56);
        const auto* def = type == scxml::Trace::Event && e.body.size ? message_of(e.r.b, e.name) : nullptr; // 照送的那支自己說的
        if (char x[200]; def && svc::format(*def, e.body.b, x, sizeof x)) t.s(" (").s(x).s(")");
        t.c('\n');
    }
}
const char* class_name(const svc::Device& d) {
    if (d.kind[0] == 'v') {
        static const char* const names[] = {"", "網路卡", "磁碟", "序列埠", "亂數", "記憶體調整", "", "", "SCSI 磁碟", "檔案共用", "", "", "", "", "", "", "顯示卡", "", "鍵盤、滑鼠"};
        uint32_t n = 0;
        for (const char* p = d.kind + 7; *p; ++p) n = n * 10 + uint32_t(*p - '0');
        return n < sizeof names / sizeof *names && *names[n] ? names[n] : "virtio";
    }
    switch (d.class_code >> 8) {
    case 0x0101: case 0x0106: case 0x0108: return "磁碟";
    case 0x0200: case 0x0280: return "網路卡";
    case 0x0300: case 0x0380: return "顯示卡";
    case 0x0403: return "音效";
    case 0x0600: case 0x0601: case 0x0604: return "橋接";
    case 0x0C03: return "USB 控制器";
    default: return "其他";
    }
}
void devices(Text& t) { // 不認得的也列：之後要靠這個找驅動
    if (!devices_finished()) t.s(service_needing(kNeedDevices) < 0 ? "還沒找過：負責找裝置的服務沒有在跑\n" : "還在找……\n");
    if (!device_count()) { t.s("沒有找到裝置\n"); return; }
    t.s("種類        在哪裡        編號            中斷\n");
    for (uint32_t i = 0; i < device_count(); ++i) {
        const auto& d = device_at(i);
        auto hex = [&](uint64_t v, int digits) { for (int k = digits; k--;) t.c("0123456789ABCDEF"[v >> (4 * k) & 15]); };
        Row r(t);
        const char* what = class_name(d);
        uint32_t over = 0; // 中文一個字 3 個 byte、2 格寬
        while (what[over]) ++over;
        over -= words::width(what);
        t.s(what); r.pad(12 + over);
        if (d.bus == svc::Bus::Pci) { t.s("PCI "); hex(d.where >> 16, 2); t.c(':'); hex(d.where >> 11 & 31, 2); t.c('.').d(d.where >> 8 & 7); }
        else hex(d.where, 9);
        r.pad(26 + over);
        t.s(d.kind); r.pad(42 + over);
        if (d.msix_count) t.s("MSI-X"); else if (d.irq_known) t.d(d.irq); else t.s("不知道");
        if (!d.stops) t.s("  （沒有驅動）");
        t.c('\n');
    }
}
// 從第 from 個字起；0 = 最近的一段，從一行的開頭。回傳下次從哪裡
uint64_t log_text(Text& t, uint64_t number) {
    const auto& k = klog();
    const uint32_t size = k.size, count = k.count;
    const char* text = reinterpret_cast<const char*>(kKlogTextVa);
    if (!size || size > (abi::kKlogPages - 1) * kPage || size & (size - 1)) return number;
    uint32_t at = uint32_t(number);
    if (!number || count - at > size) {
        at = count - (count < 3000 ? count : 3000);
        while (at != count && at && text[(at - 1) % size] != '\n') ++at;
    }
    for (; at != count && t.n < t.cap; ++at) if (const char c = static_cast<const volatile char*>(text)[at % size]; c == '\n' || (c >= ' ' && c < 127)) t.c(c);
    return at ? at : 1; // 0 的意思是「從最近的一段」
}

// 弄死或重啟它，正在用的終端機會斷：先問
bool breaks_terminal(int target) {
    if (target == kInit || g_services[target].terminal >= 0) return true;
    for (int i = 0; i < g_count; ++i) if (g_services[i].terminal == target) return true;
    return false;
}
uint64_t confirm_code(ManageOp op, int target) { // 同意的是「現在這一代」：中間換過就要重問
    const uint32_t gen = target == kInit ? table().takeovers : table().e[target].generation;
    return (uint64_t(op) << 40 | uint64_t(target + 1) << 32 | gen) * 0x9E3779B97F4A7C15ull | 1;
}
bool event_name(const char* s) {
    uint32_t n = 0;
    for (; s[n]; ++n) if (n >= 47 || !(s[n] == '.' || s[n] == '-' || s[n] == '_' || (s[n] >= '0' && s[n] <= '9') || (s[n] >= 'a' && s[n] <= 'z') || (s[n] >= 'A' && s[n] <= 'Z'))) return false;
    return n && !svc::reserved(s);
}

void names(Text& t, uint64_t which) {
    bool first = true;
    for (int i = 0; i < g_count; ++i) if (which >> i & 1) { t.s(first ? "" : "、").s(g_services[i].name); first = false; }
}
// 新服務要什麼：全部列出來，使用者看過才給
void show_wants(Text& t, const Service& s, const Grants& g) {
    const int fsd = find_service("z-fsd"), blkd = find_service("z-blkd");
    t.s("加入新的服務 ").s(s.name).s("（").d((staged_size() + 1023) / 1024).s("K，優先權 ").d(s.priority).s(s.on_invoke ? "，用到才啟動" : "").s("）。它要：\n");
    const uint32_t before = t.n;
    if (s.may_send) { t.s("  送 event 給 "); names(t, s.may_send); t.c('\n'); }
    if (s.may_call) { t.s("  請 "); names(t, s.may_call); t.s(" 做事（call）\n"); }
    if (fsd >= 0 && s.may_call >> fsd & 1) t.s("    ！看得到磁碟上所有的檔案\n");
    if (blkd >= 0 && s.may_call >> blkd & 1) t.s("    ！可以直接改寫整顆磁碟\n");
    if (s.may_invoke) { t.s("  叫起 "); names(t, s.may_invoke); t.c('\n'); }
    if (s.device[0]) t.s("  裝置 ").s(s.device).s("，和 ").d(s.dma * 4u).s("K 給裝置讀寫的記憶體\n    ！裝置可以改到任何地方的記憶體：要完全信任它才加\n");
    if (s.need & kNeedScene) t.s("  看別的服務當掉時的樣子，提議換回內建的圖\n");
    if (s.user) t.s("  用一般人能用的管理命令\n");
    if (t.n == before) t.s("  （沒有要任何權限）\n");
    if (g.send | g.call | g.invoke) t.s("現有的服務也會多這些權限：\n");
    if (g.send) { t.s("  "); names(t, g.send); t.s(" 可以送 event 給它\n"); }
    if (g.call) { t.s("  "); names(t, g.call); t.s(" 可以請它做事（call），它不回答時會等它\n"); }
    if (g.invoke) { t.s("  "); names(t, g.invoke); t.s(" 可以叫起它\n"); }
    t.s("SHA-256 ");
    for (const uint8_t b : staged_sha().b) t.c("0123456789abcdef"[b >> 4]).c("0123456789abcdef"[b & 15]);
    t.s("\n先試用 30 秒，當掉 3 次就自動移除。重開機後就不見了");
}

ManageResult start_job(Text& t, uint8_t user, ManageOp op, int target, uint64_t& number) {
    Job* free = nullptr;
    for (Job& j : table().job) {
        if (sane(j) && j.step == JobStep::Noted && j.target == target && j.user == user && j.op == uint8_t(op)) { number = j.id; return ManageResult::Started; } // 剛剛那一次：回覆沒收到，重送的
        if (sane(j) && active(j) && j.target == target) { t.s(job_name(j)).s(" 正在").s(doing(j.op)).s("（工作 ").d(j.id).s("），等它做完再試；打 ps 看得到"); return ManageResult::Busy; }
        if (!sane(j) || !active(j)) if (!free || !sane(j) || (sane(*free) && j.id < free->id)) free = &j;
    }
    if (!free) { t.s("同時在做的工作太多了，等一下再試；打 ps 看有哪些"); return ManageResult::Busy; }
    free->step = JobStep::Empty;
    svc::fence();
    const uint32_t id = table().next_job + 1;
    table().next_job = id ? id : 1;
    free->id = table().next_job;
    free->user = user;
    free->op = uint8_t(op);
    free->target = uint8_t(target);
    free->tries = free->why = 0;
    svc::fence();
    free->step = JobStep::Noted;
    number = free->id;
    return ManageResult::Started;
}
ManageResult job_result(Text& t, uint8_t user, uint64_t number, bool cancel) {
    static const char* const why[] = {"", "一直當掉，已經放棄了", "30 秒還沒準備好", "還沒開始就取消了", "它沒有在跑，也叫不起來", "新版不能用，已經退回原來的。別的服務沒有受影響", "正在換另一支服務，等它試用完（30 秒）再試",
        "不能用，已經移除，恢復成沒加過的樣子。別的服務沒有受影響", "正在換、加入或移除另一支服務，等它做完（試用要 30 秒）再試",
        "往來的服務有一支停著（gdb？），還沒放開共用的記憶體；它一放開就會移除完"};
    for (Job& j : table().job) {
        if (!sane(j) || j.id != number || (j.user != user && user != kAdmin)) continue; // 別人的：當作沒有
        if (cancel && j.step == JobStep::Noted) { j.why = 3; j.step = JobStep::Failed; }
        const auto op = ManageOp(j.op);
        t.s(doing(j.op)).s(job_name(j)).s("：");
        if (j.step == JobStep::Done) {
            if (op == ManageOp::Update) t.s("換好了，現在是版本 ").s(version_of(j.target, false)).s("。先試用 30 秒，一直當掉會自動退回。\n只換在記憶體裡：重開機就回到磁碟上的版本");
            else if (op == ManageOp::Add) t.s("加好了").s(g_services[add_target()].on_invoke ? "，有服務叫它才會啟動" : "，已經在跑").s("。先試用 30 秒，當掉 3 次會自動移除。\n只加在記憶體裡：重開機後就不見了");
            else if (op == ManageOp::Remove) t.s("移除了，恢復成沒加過的樣子");
            else t.s("做完了，現在是第 ").d(table().e[j.target].generation).s(" 代");
            return ManageResult::Done;
        }
        if (j.step == JobStep::Failed) { t.s(why[j.why < 10 ? j.why : 0]); if (j.why == 7) t.s("。打 log 看它怎麼當掉的"); if (j.why == 1 || j.why == 2 || j.why == 4) t.s("。打 state ").s(g_services[j.target].name).s(" 看它最後做了什麼"); return ManageResult::Failed; }
        if (about_add(j)) t.s(cancel ? "已經在做，會做完" : "還在做"); else t.s(cancel ? "已經在重新啟動，會做完" : life_state(j.target)); // 換到一半不能停：做的人自己收好
        return ManageResult::Running;
    }
    t.s("查不到這個工作：可能很久以前就做完了。打 ps 看現在的樣子");
    return ManageResult::NoJob;
}

ManageResult absent(Text& t, const char* name) {
    words::Closest like(name);
    for (int i = 0; i < g_count; ++i) if (g_services[i].name[0]) like.look(g_services[i].name);
    t.s("沒有叫「").typed(name).s("」的服務");
    if (like.best) t.s("，是不是要 ").s(like.best).s("？"); else t.s("。打 ps 看有哪些");
    return ManageResult::Absent;
}

ManageResult handle(int from, uint64_t what, uint64_t& number, char (&arg)[256], Text& t) {
    const uint8_t user = g_services[from].user;
    const auto op = ManageOp(what & 0xFF);
    const bool check = what & svc::kManageCheck;
    const Rule* rule = nullptr;
    for (const Rule& r : kRules) if (r.op == op) rule = &r;
    if (!user || !rule) { t.s("這個終端機不能下命令"); return ManageResult::Denied; }
    if (rule->admin && user != kAdmin) { t.s(rule->name).s(" 只有管理者可以用，請管理者來做"); return ManageResult::Denied; }
    if (rule->dev && !kDev) { t.s(rule->name).s(" 只有開發版才有。").s(op == ManageOp::Kill ? "要重新啟動服務，用 restart" : "打 help 看可以用哪些"); return ManageResult::Denied; }
    char* more = arg; // 「服務 事件」
    while (*more && *more != ' ') ++more;
    if (*more) *more++ = 0;
    int target = -1;
    if (op == ManageOp::Stage && eq(arg, "+")) target = kMaxServices; // add：還不知道是哪一支
    if (op == ManageOp::Chart) { // z-shell 的 session 要知道編號：之後用 session.view 說給 z-chart
        const uint8_t who = uint8_t(number);
        const int from = who == svc::kInitNumber ? kInit : svc::index_of_number(who, uint32_t(g_count));
        if (number >> 8) target = from < 0 ? kInit : number >> 8 == 1 ? chart_next(from, 1) : number >> 8 == 2 ? chart_next(from, -1) : from;
        else if (!*arg) target = table().last_crash && int(table().last_crash) <= g_count && g_services[table().last_crash - 1].name[0] ? int(table().last_crash) - 1 : kInit;
        else target = eq(arg, "z-init") ? kInit : find_service(arg);
        if (target < 0) return absent(t, arg);
        number = chart_number(target);
        return ManageResult::Ok;
    }
    if (rule->target && target < 0) {
        target = op == ManageOp::Kill && eq(arg, "z-init") ? kInit : find_service(arg);
        if (target < 0) return absent(t, arg);
        const bool on = target == kInit ? role_in("supervise") : life_in(target, "running") || life_in(target, "held");
        if (!on && op != ManageOp::State && op != ManageOp::Restart && op != ManageOp::Stage && op != ManageOp::Rollback && op != ManageOp::Remove) { t.s(name_of(target)).s(" 沒有在跑（").s(target == kInit ? "?" : life_state(target)).s("）。打 restart ").s(name_of(target)).s(" 讓它重新啟動"); return ManageResult::Absent; }
        if (op == ManageOp::Restart && g_services[target].on_invoke && !table().e[target].owner) { t.s(name_of(target)).s(" 要由別的服務叫起來，不能自己啟動"); return ManageResult::Absent; }
        if (op == ManageOp::Gdb && g_services[target].need & kNeedDebug) { t.s(name_of(target)).s(" 就是負責除錯的，看不了自己。換一支試試"); return ManageResult::BadArgs; }
        if (op == ManageOp::Send && !event_name(more)) { t.s("「").typed(more).s("」不能當 event 送：只能用英文、數字、. - _，而且 done、error、peer 開頭的只有系統能送。例如 send ").s(name_of(target)).s(" ping"); return ManageResult::BadArgs; }
        if ((op == ManageOp::Kill || op == ManageOp::Restart) && breaks_terminal(target)) {
            const uint64_t code = confirm_code(op, target);
            if (check || !number) {
                number = code;
                t.s(rule->name).s(" ").s(name_of(target)).s(target == kInit ? "：備援會接手，其他服務照常跑" : "：終端機會斷一下，正在做的命令會看不到結果");
                return ManageResult::Confirm;
            }
            if (number != code) { t.s(name_of(target)).s(" 剛剛又重新啟動過，和你同意的時候不一樣了。請再下一次命令"); return ManageResult::Changed; }
        }
    }
    if (op == ManageOp::Stage) {
        const char* no = stage(*more == 'c' ? 'c' : *more == 'm' ? 'm' : *more == 'l' ? 'l' : 'e', uint32_t(number), t.p, uint32_t(number >> 32) < t.cap ? uint32_t(number >> 32) : t.cap);
        if (no) { t.s(no); return ManageResult::Busy; }
        return ManageResult::Ok;
    }
    if (op == ManageOp::Update) { // 新版拿到的權能照清單，不會因為換版變多
        if (const char* no = staged_problem(target)) { t.s("這個檔案不能用：").s(no); return ManageResult::BadArgs; }
        const uint64_t code = (confirm_code(op, target) ^ staged_code()) | 1; // 服務是不是同一代、檔案是不是同一份
        if (check || !number) {
            staged_agree();
            number = code;
            t.s("把 ").s(g_services[target].name).s(" 換成新的檔案（版本 ").s(version_of(target, false)).s(" → ").s(version_of(target, true)).s("），它會重新啟動一次").s(breaks_terminal(target) ? "，終端機會斷一下" : "").s("；權限不變");
            return ManageResult::Confirm;
        }
        if (number != code || !staged_agreed()) { t.s("檔案或服務和你同意的時候不一樣了。請再下一次命令"); return ManageResult::Changed; }
    }
    if (op == ManageOp::Reload) { // 圖決定它怎麼做事：和換程式一樣，先看過才換
        const uint64_t code = (confirm_code(op, target) ^ staged_code()) | 1;
        if (check || !number) {
            if (!staged_size()) { t.s("沒有收到檔案"); return ManageResult::BadArgs; }
            staged_agree();
            number = code;
            t.s("把 ").s(g_services[target].name).s(" 的狀態圖換成新的檔案（").d(staged_size()).s(" bytes），它會重新啟動一次").s(breaks_terminal(target) ? "，終端機會斷一下" : "").s("；程式不變");
            return ManageResult::Confirm;
        }
        if (number != code || !staged_agreed()) { t.s("檔案或服務和你同意的時候不一樣了。請再下一次命令"); return ManageResult::Changed; }
    }
    if (op == ManageOp::Add) {
        static Service s;
        static Grants g;
        if (const char* no = add_problem(s, g)) { t.s("這個檔案不能加：").s(no); return ManageResult::BadArgs; }
        const uint64_t code = staged_code();
        if (check || !number) { staged_agree(); number = code; show_wants(t, s, g); return ManageResult::Confirm; }
        if (number != code || !staged_agreed()) { t.s("檔案和你同意的時候不一樣了。請再下一次命令"); return ManageResult::Changed; }
        return start_job(t, user, op, kNew, number);
    }
    if (op == ManageOp::Remove) {
        const Service& s = g_services[target];
        if (!is_added(target)) { t.s(s.name).s(" 是開機清單裡的，不能移除。只有用 add 加入的可以"); return ManageResult::BadArgs; }
        const uint64_t code = confirm_code(op, target);
        if (check || !number) {
            number = code;
            t.s("移除 ").s(s.name).s("：它會停下來，權限全部收回");
            uint64_t near = neighbors(target);
            for (int i = 0; i < g_count; ++i) if (g_services[i].may_invoke >> target & 1) near |= bit(i);
            if (near) { t.s("。這些服務在用它，之後就找不到它了："); names(t, near); }
            return ManageResult::Confirm;
        }
        if (number != code) { t.s(s.name).s(" 剛剛又重新啟動過，和你同意的時候不一樣了。請再下一次命令"); return ManageResult::Changed; }
    }
    if (op == ManageOp::Rollback && !add_in("idle")) { t.s("正在加入或移除另一支服務，等它做完再試"); return ManageResult::Busy; }
    if (op == ManageOp::Rollback && !rollback_possible(target)) { t.s(g_services[target].name).s(" 沒有上一版可以退回"); return ManageResult::BadArgs; }
    if (check) return ManageResult::Ok;
    switch (op) {
    case ManageOp::Reload:
        if (!staged_chart(target)) { t.s("這張圖不能用，沒有換（打 log 看原因）"); return ManageResult::BadArgs; }
        t.s("換好了，用新的圖重新啟動。只換在記憶體裡：重開機就回到原來的");
        return ManageResult::Ok;
    case ManageOp::Ps: ps(t, user); return ManageResult::Ok;
    case ManageOp::State: show_state(t, target); return ManageResult::Ok;
    case ManageOp::Send:
        if (!send_event(target, more)) { t.s(name_of(target)).s(" 現在收不下 event（排隊滿了），等一下再試"); return ManageResult::Busy; }
        t.s("送出去了");
        return ManageResult::Ok;
    case ManageOp::Kill:
        if (target == kInit) g_die = true;
        else kill_service(target);
        t.s("弄當掉 ").s(name_of(target)).s(" 了，會照平常的方式回來");
        return ManageResult::Ok;
    case ManageOp::Update:
    case ManageOp::Rollback:
    case ManageOp::Remove:
    case ManageOp::Restart: return start_job(t, user, op, target, number);
    case ManageOp::Gdb: number = svc::number_of_index(uint32_t(target)); return ManageResult::Ok;
    case ManageOp::Log: number = log_text(t, number); return ManageResult::Ok;
    case ManageOp::Devices: devices(t); return ManageResult::Ok;
    case ManageOp::Job: return job_result(t, user, number, false);
    case ManageOp::Cancel: return job_result(t, user, number, true);
    case ManageOp::Stage: case ManageOp::Add: case ManageOp::Chart: break;
    }
    return ManageResult::BadArgs;
}
} // namespace

void kill_service(int id) {
    const uint32_t t = base(id) + kThread;
    call(t, Method::Suspend);
    call(t, Method::SetRegs, 8, svc::kStackTop - 64, 0); // 空指標那一頁
    call(t, Method::Resume);
}

void on_manage(int id, const Msg& m) {
    Msg r;
    if (!g_services[id].user) {
        r.tag = uint64_t(1) << 32;
        ipc(Op::Reply, 0, r);
        return;
    }
    auto& page = *reinterpret_cast<svc::Manage*>(kManageVa + uint64_t(id) * kPage);
    char arg[256]; // 先抄出來再檢查：對方可能還在改
    for (uint32_t i = 0; i < sizeof arg; ++i) arg[i] = static_cast<const volatile char*>(page.arg)[i];
    arg[255] = 0;
    Text t{page.text, sizeof page.text};
    uint64_t number = m.mr[1];
    r.mr[0] = uint64_t(handle(id, m.mr[0], number, arg, t));
    r.mr[1] = t.n;
    r.mr[2] = number;
    r.tag = 3;
    ipc(Op::Reply, 0, r);
    if (g_die) *reinterpret_cast<volatile int*>(g_info->magic - abi::kInitInfoMagic) = 1; // kill z-init
}

bool note_restart(int id) {
    char none[1];
    Text t{none, 0};
    uint64_t number = 0;
    return start_job(t, kAdmin, ManageOp::Restart, id, number) == ManageResult::Started;
}
bool jobs_active() {
    for (const Job& j : table().job) if (sane(j) && active(j)) return true;
    return false;
}

// 每 100 ms。先記再動手：做到一半換人，接手的看得出來，重做一次結果也一樣
void manage_tick() {
    for (Job& j : table().job) {
        if (!sane(j) || !active(j)) continue;
        if (about_add(j)) { // 換人接手也一樣：z-add 從自己的紀錄接著做
            const bool adding = ManageOp(j.op) == ManageOp::Add;
            if (j.step == JobStep::Noted) {
                j.since = now();
                svc::fence();
                j.step = JobStep::Acting;
                if (!(adding ? add_begin() : remove_begin(j.target))) { j.why = 8; j.step = JobStep::Failed; }
            } else if (adding && add_ready()) j.step = JobStep::Done;
            else if (adding && add_in("idle")) { j.why = 7; j.step = JobStep::Failed; }
            else if (!adding && !is_added(j.target) && add_in("idle")) j.step = JobStep::Done;
            else if (now() - j.since > 60 * g_info->clock_hz) { j.why = adding ? 2 : 9; j.step = JobStep::Failed; }
            continue;
        }
        const Entry& e = table().e[j.target];
        if (j.step == JobStep::Noted) {
            j.generation = e.generation;
            j.since = now();
            j.tries = 1;
            svc::fence();
            j.step = JobStep::Acting;
            const auto op = ManageOp(j.op);
            if (op == ManageOp::Restart) restart(j.target);
            else if (!(op == ManageOp::Update ? update_begin(j.target) : rollback_begin(j.target))) { j.why = 6; j.step = JobStep::Failed; }
            continue;
        }
        if (ManageOp(j.op) == ManageOp::Update) { // 新版準備好了，或退回來了
            if (update_ready(j.target)) j.step = JobStep::Done;
            else if (update_in("idle") && (update_failed() || now() - j.since > 2 * g_info->clock_hz)) { j.why = 5; j.step = JobStep::Failed; }
            else if (now() - j.since > 60 * g_info->clock_hz) { j.why = 2; j.step = JobStep::Failed; }
            continue;
        }
        if (e.generation != j.generation && e.state == State::Running) { j.step = JobStep::Done; continue; }
        if (e.generation != j.generation && (e.state == State::Abandoned || e.state == State::Refused)) { j.why = 1; j.step = JobStep::Failed; continue; }
        if (now() - j.since > 30 * g_info->clock_hz) { j.why = 2; j.step = JobStep::Failed; continue; }
        if (e.generation == j.generation && now() - j.since > g_info->clock_hz * j.tries) { // 前一隻 z-init 還沒動手就死了
            if (e.state == State::Off || j.tries >= 3) { j.why = 4; j.step = JobStep::Failed; continue; }
            ++j.tries;
            restart(j.target);
        }
    }
}

} // namespace zeton::zi
