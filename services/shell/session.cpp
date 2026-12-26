// z-shell — class session：z-session.scxml，一個終端機（階段二 §7）
//
// 字不經過圖：打字、退格、印字都在這裡，按了 Enter 才有 event。正在打的那一行放在共用頁，送字的那支要印別的東西時會先清掉、再畫回來。
// 能不能做由 z-init 決定（services/init/manage.cpp），這裡只負責問和印。
#include "shell.h"

ZT_CHART("z-session.scxml")

using svc::ManageOp, svc::ManageResult;

// help 照要做的事分類，順序就是這裡的順序。title 不是空的 = 從這裡開始是新的一類
struct session::Command { const char* name; ManageOp op; uint8_t args; const char *title, *usage, *what, *example, *missing; lister::What files = lister::What::None; uint8_t least = 255; }; // files：不經過 z-init，問 z-fsd。least：參數最少幾個（沒寫就是剛好 args 個）
const session::Command session::kCommands[] = {
    {"ps", ManageOp::Ps, 0, "看現在怎樣", "ps", "有哪些服務、在做什麼、重啟過幾次、用了多少記憶體", "ps", ""},
    {"state", ManageOp::State, 1, "", "state <服務>", "它現在在哪個 state、最近收到什麼 event", "state z-gfx", "要看哪一支服務"},
    {"chart", ManageOp::Chart, 1, "", "chart [服務]", "在螢幕上看它的流程圖，現在的 state 會亮；不寫就看最近當掉的那支。按 q 離開", "chart z-fsd", "要看哪一支服務", lister::What::None, 0},
    {"dev", ManageOp::Devices, 0, "", "dev", "這台電腦有哪些裝置", "dev", ""},
    {"ls", ManageOp::Ps, 1, "看檔案", "ls [路徑]", "資料夾裡有什麼；不寫路徑就是有哪些磁碟", "ls /boot/Zeton", "", lister::What::Ls, 0},
    {"cat", ManageOp::Ps, 1, "", "cat <檔案>", "印出文字檔的內容", "cat /boot/Zeton/services.xml", "要看哪個檔案", lister::What::Cat},
    {"find", ManageOp::Ps, 1, "", "find <字>", "照檔名、日期、種類找檔案", "find .scxml", "要找什麼", lister::What::Find},
    {"log", ManageOp::Log, 0, "", "log", "最近的日誌，一直印到按 Ctrl+C", "log", ""},
    {"restart", ManageOp::Restart, 1, "出問題的時候", "restart <服務>", "重新啟動；已經放棄的也救得回來", "restart z-gfx", "要重新啟動哪一支服務"},
    {"reload", ManageOp::Reload, 2, "", "reload <服務> [檔案]", "換狀態圖；不寫檔案就用磁碟上它那一張", "reload z-gfx", "要換哪一支服務", lister::What::None, 1},
    {"update", ManageOp::Update, 2, "", "update <服務> [檔案]", "換成新版的程式，不好會自動退回（只有開發版）", "update z-gfx /boot/new/z-gfx.elf", "要換哪一支服務", lister::What::None, 1},
    {"rollback", ManageOp::Rollback, 1, "", "rollback <服務>", "退回換版以前的程式（只有開發版）", "rollback z-gfx", "要退回哪一支服務"},
    {"add", ManageOp::Add, 1, "", "add <檔案>", "加入一支新的服務；重開機後就不見了（只有開發版）", "add /boot/new/z-extra.elf", "要加哪個檔案"},
    {"remove", ManageOp::Remove, 1, "", "remove <服務>", "移除用 add 加入的服務（只有開發版）", "remove z-extra", "要移除哪一支服務"},
    {"gdb", ManageOp::Gdb, 1, "", "gdb <服務>", "把這條序列埠借給 gdb 用（只有開發版）", "gdb z-demo", "要看哪一支服務"},
    {"send", ManageOp::Send, 2, "測試（只有開發版）", "send <服務> <event>", "送一個 event 給它", "send z-demo ping", "要送給哪一支服務、哪個 event"},
    {"kill", ManageOp::Kill, 1, "", "kill <服務>", "故意弄當掉，看它會不會自己回來", "kill z-demo", "要弄當掉哪一支服務"},
};

bool session::open(const zt::Terminal& t) {
    peer = t.peer;
    term = t.page;
    me = zt::open("z-session.scxml", this, -1, t.peer);
    return me >= 0;
}

// ---- 印 ----
void session::show(const char* prompt) {
    char now[sizeof term->line];
    uint32_t len = 0;
    auto add = [&](const char* s) { for (; *s && len < sizeof now; ++s) now[len++] = *s; };
    add(prompt);
    if (*prompt) add(typed);
    term->line_seq = term->line_seq | 1; // 奇數 = 正在改
    svc::fence();
    for (uint32_t i = 0; i < len; ++i) term->line[i] = now[i];
    term->line_len = len;
    svc::fence();
    term->line_seq = term->line_seq + 1;
    zt::wake(peer);
}
void session::say(const char* s) {
    sent = size = 0;
    while (*s && size < sizeof text - 1) text[size++] = *s++;
    if (size) text[size++] = '\n';
}
void session::more(const char* s) { while (*s && size < sizeof text - 1) text[size++] = *s++; }
void session::help(const char* about) {
    sent = size = 0;
    for (const Command& c : kCommands) {
        if (about) {
            if (!zt::same(c.name, about)) continue;
            more(c.usage); more("\n  "); more(c.what); more("\n  例如：zeton> "); more(c.example); more("\n");
            return;
        }
        if (*c.title) { more(size ? "\n" : ""); more(c.title); more("\n"); }
        more("  "); more(c.usage);
        for (uint32_t w = words::width(c.usage); w < 22; ++w) more(" ");
        more(c.what); more("\n");
    }
    more("\nhelp <命令> 有例子；Ctrl+C 停止，Ctrl+U 清掉整行\n");
}
void session::keep(const zt::Managed& r) {
    sent = size = 0;
    for (; size < r.size && size < sizeof text - 1; ++size) text[size] = r.text[size];
    if (size && text[size - 1] != '\n') text[size++] = '\n';
}
void session::fail(const zt::Managed& r) {
    keep(r);
    switch (r.result) {
    case ManageResult::Absent: return zt::post("error.absent");
    case ManageResult::Busy: return zt::post("error.busy");
    case ManageResult::NoJob: return zt::post("error.job");
    case ManageResult::BadArgs: return zt::post("error.args");
    case ManageResult::Changed: return zt::post("error.changed");
    default: return zt::post("error.denied");
    }
}
bool session::pump() {
    if (sent < size) {
        sent += svc::term_put(term->out, term->out_head, term->out_tail, text + sent, size - sent);
        zt::wake(peer);
    }
    return sent == size;
}

// ---- 打字 ----
bool session::edit(char c) {
    if (escape) { // ESC [ … 或 ESC O 加一個字：到 @ 以後的字為止
        if (escape == 1 && (c == '[' || c == 'O')) escape = 2;
        else if (escape == 1 || (c >= '@' && c <= '~')) escape = 0;
        return false;
    }
    const uint32_t code = coming.take(uint8_t(c));
    if (code == words::Utf8::kMore || code == words::Utf8::kBad) return false; // 不成字的不要
    if (code == '\r' || code == '\n') return true;
    if (code == 27) escape = 1;
    else if (code == 8 || code == 127) n = words::back(typed, n); // 一次一個字，中文也是
    else if (code == 21) n = 0; // Ctrl+U：整行不要
    else if (code >= ' ') {
        typed[n] = 0;
        if (n + coming.n < sizeof typed && words::width(typed) + words::width(code) <= kColumns) for (uint32_t i = 0; i < coming.n; ++i) typed[n++] = coming.b[i];
    }
    typed[n] = 0;
    return false;
}
bool session::tick() {
    if (me < 0 || !usable) return false;
    const bool asking = zt::in(me, "confirming");
    for (int c; waiting < sizeof ahead && (c = svc::term_get(term->in, term->in_head, term->in_tail)) >= 0;) {
        if (c != 3) { ahead[waiting++] = char(c); continue; }
        waiting = n = escape = 0; // Ctrl+C：打到一半的、先打好的都不要
        coming.reset();
        typed[0] = 0;
        if (zt::in(me, "prompt")) show("zeton> ");
        else zt::post_to(me, "key.cancel");
        return true;
    }
    if (zt::in(me, "prompt") || asking) {
        const char* prompt = asking ? "要做的話打 yes> " : "zeton> ";
        if (!pump()) return true; // 上一個結果（「沒有做」這種）先印完
        uint32_t used = 0;
        bool enter = false;
        while (used < waiting && !enter) {
            enter = edit(ahead[used++]);
            if (ahead[used - 1] == '\r' && used < waiting && ahead[used] == '\n') ++used; // 有些終端機 Enter 送兩個字
        }
        for (uint32_t i = used; i < waiting; ++i) ahead[i - used] = ahead[i];
        waiting -= used;
        if (enter) { // 那一行變成印出去的字，最下面空出來
            char echo[sizeof typed + 40];
            uint32_t k = 0;
            for (const char* s = prompt; *s; ++s) echo[k++] = *s;
            for (uint32_t i = 0; i < n; ++i) echo[k++] = typed[i];
            echo[k++] = '\n';
            svc::term_put(term->out, term->out_head, term->out_tail, echo, k);
            for (uint32_t i = 0; i <= n; ++i) line[i] = typed[i];
            n = 0;
            typed[0] = 0;
            show("");
            zt::post_to(me, !asking ? "line.ready" : zt::same(line, "yes") ? "answer.yes" : "answer.no");
        } else if (used) show(prompt);
        return used != 0; // 等下一個字：z-debugd 會叫醒這裡
    }
    if (zt::in(me, "charting")) { keys(); return true; }
    if (zt::in(me, "working") || zt::in(me, "cancelling")) { if (pump() && sys::now() >= next) ask(); }
    else if (zt::in(me, "printing") && pump()) zt::post_to(me, "done");
    return true;
}

// 看流程圖的時候按的鍵：← → 換一支服務，Tab 換它的另一份圖，↑ ↓（PageUp、PageDown）捲動，Home 回到跟著現在的 state，q、Esc 離開
void session::aim(uint64_t how) { // 問 z-init 那一支是第幾號、有幾份圖、現在畫的從第幾行開始
    const auto r = zt::manage(ManageOp::Chart, "", how | looking.service);
    if (r.result != ManageResult::Ok) return;
    looking.service = uint8_t(r.value);
    copies = uint8_t(r.value >> 8);
    first = uint16_t(r.value >> 16);
}
void session::keys() {
    int by = 0;
    bool moved = false;
    auto turn = [&](uint64_t how) { aim(how); looking.copy = 1; looking.top = 0; by = 0; moved = true; };
    const bool alone = escape == 1 && !waiting; // 上次最後是 ESC，後面沒有東西：真的按了 Esc
    for (uint32_t i = 0; i < waiting && !alone; ++i) {
        const char c = ahead[i];
        if (!escape) {
            if (c == 27) escape = 1;
            else if (c == 'q' || c == 'Q') { waiting = 0; return zt::post_to(me, "key.cancel"); }
            else if (c == '\t') { aim(svc::kChartThis); looking.copy = uint8_t(looking.copy < copies ? looking.copy + 1 : 1); looking.top = 0; by = 0; moved = true; }
            continue;
        }
        if (escape == 1) { escape = c == '[' || c == 'O' ? 2 : 0; continue; }
        if (c == 'A') by -= 3;
        else if (c == 'B') by += 3;
        else if (c == '5') by -= 20;
        else if (c == '6') by += 20;
        else if (c == 'C') turn(svc::kChartNext);
        else if (c == 'D') turn(svc::kChartBack);
        else if (c == 'H' || c == '1') { looking.top = 0; by = 0; moved = true; }
        if (c >= '@' && c <= '~') escape = 0;
    }
    waiting = 0;
    if (alone) { escape = 0; return zt::post_to(me, "key.cancel"); }
    if (by) {
        aim(svc::kChartThis);
        int from = looking.top ? looking.top : first;
        if (from > first + 45) from = first; // 已經到底了還一直按：從看得到的地方算
        from += by;
        looking.top = uint16_t(from < 1 ? 1 : from);
        moved = true;
    }
    if (moved) zt::post_to(me, "view.moved");
}

// ---- 圖上的 state ----
void session::offline() {
    usable = false;
    n = waiting = escape = 0;
    coming.reset();
    typed[0] = 0;
    term->in_tail = term->in_head; // 斷線以前打的不算
    show("");
    zt::timeout(5000);
}
void session::prompt() {
    show("zeton> ");
    zt::timeout(30000);
}
void session::parsing() {
    char* word[4] = {};
    uint32_t count = 0;
    char* p = line;
    while (*p == ' ') ++p;
    static char copy[sizeof line]; // 命令名稱切開，參數照原樣交給 z-init（中間只留一個空白）
    uint32_t k = 0;
    for (; *p && count < 4; ++count) {
        word[count] = &copy[k];
        while (*p && *p != ' ' && k < sizeof copy - 2) copy[k++] = *p++;
        copy[k++] = 0;
        while (*p == ' ') ++p;
    }
    if (!count) return zt::post("line.empty");
    command = nullptr;
    number = 0;
    const bool helping = zt::same(word[0], "help");
    if (helping && count == 1) { args[0] = 0; return zt::post("done"); }
    const char* name = word[helping ? 1 : 0];
    words::Closest like(name);
    for (const Command& c : kCommands) { if (zt::same(c.name, name)) command = &c; like.look(c.name); }
    if (!helping) like.look("help");
    if (!command) { // 只提示，不替人執行
        sent = size = 0;
        more("沒有「"); more(name); more("」這個命令");
        if (like.best) { more("，是不是要 "); more(like.best); more("？\n"); }
        else more("。打 help 看有哪些\n");
        return zt::post("error.unknown");
    }
    if (helping) {
        command = nullptr;
        for (k = 0; name[k]; ++k) args[k] = name[k];
        args[k] = 0;
        return zt::post("done");
    }
    if (count - 1 != command->args && (command->least == 255 || count - 1 < command->least || count - 1 > command->args)) {
        sent = size = 0;
        more(command->name);
        if (count - 1 < command->args) { more(" 後面要說"); more(command->missing); }
        else more(command->args ? " 後面的字太多了" : " 後面不用再打別的");
        more("。例如："); more(command->example); more("\n");
        return zt::post("error.args");
    }
    k = 0;
    for (uint32_t i = 1; i < count; ++i) { if (i > 1) args[k++] = ' '; for (const char* s = word[i]; *s; ++s) args[k++] = *s; }
    args[k] = 0;
    if (command->files != lister::What::None) return zt::post("done"); // 看檔案：誰都可以
    if (command->op == ManageOp::Reload || command->op == ManageOp::Update) {
        const auto may = zt::manage(ManageOp::Stage, word[1], 0, true); // 先看有沒有這支、准不准，才去讀檔案
        if (may.result != ManageResult::Ok) return fail(may);
        if (!fetch(word, count)) return zt::post("error.args");
        for (k = 0; word[1][k]; ++k) args[k] = word[1][k];
        args[k] = 0;
    }
    if (command->op == ManageOp::Add) { // 哪一支寫在檔案裡
        const auto may = zt::manage(ManageOp::Add, "", 0, true);
        if (may.result == ManageResult::Denied) return fail(may);
        char* staged[3] = {word[0], const_cast<char*>("+"), word[1]};
        if (!fetch(staged, 3)) return zt::post("error.args");
        args[0] = 0;
    }
    const auto r = zt::manage(command->op, args, 0, true);
    if (r.result == ManageResult::Ok) return zt::post("done");
    if (r.result != ManageResult::Confirm) return fail(r);
    keep(r);
    number = r.value;
    zt::post("command.risky");
}
bool session::fetch(char* const* word, uint32_t count) {
    static char path[256];
    const bool chart = command->op == ManageOp::Reload;
    uint32_t n = 0;
    auto add = [&](const char* p) { for (; *p && n < sizeof path - 12; ++p) path[n++] = *p; path[n] = 0; };
    sent = size = 0;
    if (count > 2) add(word[2]); else { add("/boot/Zeton/services/"); add(word[1]); add(chart ? ".scxml" : ".elf"); }
    if (!files.send(word[1], chart ? "chart" : "elf", path, text, sizeof text, size)) return false;
    if (chart || n < 4 || !zt::same(path + n - 4, ".elf")) return true;
    n -= 4;
    add(".statemap"); // 有就一起帶：當掉時才說得出在哪個 state
    if (!files.send(word[1], "map", path, text, sizeof text, size)) size = 0;
    n -= 9;
    add(".layout"); // 流程圖排好的位置：有才看得到圖
    if (!files.send(word[1], "layout", path, text, sizeof text, size)) size = 0;
    return true;
}
void session::confirming() {
    zt::timeout(30000);
    pump(); // 先印會影響什麼
    show("要做的話打 yes> ");
}
void session::running() {
    zt::timeout(5000);
    if (!command) { // help
        help(*args ? args : nullptr);
        return zt::post("done");
    }
    if (command->files != lister::What::None) { size = sent = 0; next = 0; files.begin(command->files, args); return zt::post("job.started"); }
    if (command->op == ManageOp::Log) { size = sent = 0; next = 0; return zt::post("job.started"); }
    const auto r = zt::manage(command->op, args, number);
    if (r.result == ManageResult::Started) {
        size = sent = 0;
        number = r.value;
        next = 0;
        return zt::post("job.started");
    }
    if (r.result != ManageResult::Ok) return fail(r);
    if (command->op == ManageOp::Chart) {
        looking = {.service = uint8_t(r.value), .copy = 1, .top = 0};
        copies = uint8_t(r.value >> 8);
        return zt::post("view.opened");
    }
    if (command->op != ManageOp::Gdb) { keep(r); return zt::post("done"); }
    if (zt::send("z-debugd", msg::cmd::gdb{.service = uint8_t(r.value)})) return; // 成功的話序列埠交出去，先收到 term.gone
    say("z-debugd 現在不在，序列埠沒辦法借給 gdb。打 restart z-debugd 再試一次");
    zt::post("error.absent");
}
void session::ask() {
    if (command->files != lister::What::None) {
        size = sent = 0; // 上一段印完了才會叫到這裡
        const auto r = files.go(text, sizeof text, size);
        pump();
        next = 0;
        if (r != lister::Step::More) zt::post_to(me, r == lister::Step::Done ? "job.done" : "job.failed");
        return;
    }
    if (command->op == ManageOp::Log) {
        const bool first = !number;
        const auto r = zt::manage(ManageOp::Log, "", number);
        if (r.result != ManageResult::Ok) return fail(r);
        number = r.value;
        // 日誌本來就會印在這個終端機上：只補印以前的，後面的等它自己出現
        if (first || !term->shows_log) keep(r);
        next = sys::now() + zt::clock_hz() / 10;
        pump();
        return;
    }
    const auto r = zt::manage(stopping ? ManageOp::Cancel : ManageOp::Job, "", number);
    next = sys::now() + zt::clock_hz() / (stopping ? 5 : 1); // 每秒問一次
    if (r.result == ManageResult::Running) return;
    keep(r);
    zt::post_to(me, r.result == ManageResult::Done ? "job.done" : r.result == ManageResult::Failed ? "job.failed" : "error.job");
}
void session::working() { stopping = false; }
void session::cancelling() {
    zt::timeout(5000);
    stopping = true;
    next = 0;
    if (command->files != lister::What::None) files.stop();
    else if (command->op != ManageOp::Log) return;
    size = sent = 0;
    zt::post("job.done");
}
void session::charting() {
    zt::timeout(1000);
    size = sent = escape = 0;
    show("← → 換服務，Tab 換圖，↑ ↓ 捲動，Home 跟著現在的 state，q 離開");
}
void session::refused() { // z-chart 說不能畫
    const bool logging = zt::get<msg::chart::failed>().reason == msg::chart::FAIL_REASON_LOGGING;
    say(logging ? "畫面正在收日誌，沒辦法看圖。平常的開機（不收日誌）才看得到" : "這台沒有螢幕，看不到流程圖。打 state <服務> 看它現在在哪個 state");
}
void session::printing() { if (pump()) zt::post("done"); }
void session::absent() {
    usable = false;
    zt::timeout(30000);
}
