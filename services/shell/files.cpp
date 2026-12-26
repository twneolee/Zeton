// z-shell — class lister：ls、cat、find。檔案都在 z-fsd，這裡只問和排版（zeton/rpc/fsd.proto）
//
// 一次只做一點就回去：中間按 Ctrl+C 停得下來。磁碟在重設時 z-fsd 會等它回來（最多 10 秒）才回覆。
#include "shell.h"

namespace api = rpc::fsd;
namespace {
struct Out {
    char* p;
    uint32_t cap;
    uint32_t& n;
    void s(const char* t) { while (*t && n < cap - 1) p[n++] = *t++; }
};
void number(Out& o, uint64_t v, int least = 1) {
    char t[21];
    int i = 20;
    t[i] = 0;
    for (; v || least > 0; v /= 10, --least) t[--i] = char('0' + v % 10);
    o.s(t + i);
}
void size_text(Out& o, uint64_t v) {
    if (v < 10000) { number(o, v); o.s(" B"); }
    else if (v < 10000ull << 10) { number(o, (v + 1023) >> 10); o.s(" KB"); }
    else { number(o, (v + (1 << 20) - 1) >> 20); o.s(" MB"); }
}
void date_text(Out& o, uint32_t d) { number(o, d >> 16, 4); o.s("-"); number(o, d >> 8 & 255, 2); o.s("-"); number(o, d & 255, 2); }
const char* problem(zt::Called c, uint8_t r) {
    if (c == zt::Called::Refused) return "z-fsd 是別的版本，不認得這個請求";
    if (c != zt::Called::Ok) return "z-fsd 現在不在。打 ps 看它怎麼了";
    switch (r) {
    case api::RESULT_NOT_FOUND: return "沒有這個檔案或資料夾。打 ls 看有哪些";
    case api::RESULT_GONE: return "磁碟不見了";
    case api::RESULT_DAMAGED: return "這部分的磁碟內容壞了，讀不出來";
    case api::RESULT_BUSY: return "開著的檔案太多，等一下再試";
    default: return "讀不出來";
    }
}
char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
bool contains(const char* s, const char* want) {
    for (; *s; ++s) {
        uint32_t i = 0;
        while (want[i] && lower(s[i]) == lower(want[i])) ++i;
        if (!want[i]) return true;
    }
    return !*want;
}
} // namespace

void lister::begin(What w, const char* a) {
    stop();
    what = w;
    count = seen = 0;
    at = total = 0;
    depth = 0;
    level[0] = {0, 0};
    uint32_t n = 0;
    if (w != What::Find && *a != '/') path[n++] = '/'; // 前面的 / 可以不寫
    for (const char* s = w == What::Find ? "" : a; *s && n < 255; ++s) path[n++] = *s;
    path[n] = 0;
    for (n = 0; a[n] && n < sizeof about - 1; ++n) about[n] = a[n];
    about[n] = 0;
}
void lister::stop() {
    if (file) { api::close_reply a; zt::call<api::close>("z-fsd", {.file = file}, a); }
    file = 0;
    what = What::None;
}
bool lister::send(const char* service, const char* kind, const char* from, char* text, uint32_t cap, uint32_t& size) {
    Out o{text, cap, size};
    static api::open_request q;
    q = {};
    for (uint32_t i = 0; from[i] && i < 255; ++i) q.path[i] = from[i];
    api::open_reply f;
    auto c = zt::call<api::open>("z-fsd", q, f);
    if (c != zt::Called::Ok || f.result) { o.s(from); o.s("："); o.s(problem(c, f.result)); o.s("\n"); return false; }
    char arg[64];
    uint32_t n = 0;
    for (const char* s : (const char* const[]){service, " ", kind}) while (*s && n < sizeof arg - 1) arg[n++] = *s++;
    arg[n] = 0;
    auto* page = reinterpret_cast<svc::Manage*>(svc::kManageVa);
    bool good = f.size;
    if (!good) o.s("這是空的檔案\n");
    for (uint64_t at = 0; good && at < f.size;) {
        api::read_reply r;
        c = zt::call<api::read>("z-fsd", {.file = f.file, .count = svc::kCallData, .offset = at}, r);
        if (c != zt::Called::Ok || r.result || !r.count) { o.s(problem(c, r.result)); o.s("\n"); good = false; break; }
        const uint8_t* data = zt::call_data("z-fsd");
        for (uint32_t k = 0; good && k < r.count;) {
            const uint32_t part = r.count - k < sizeof page->text ? r.count - k : uint32_t(sizeof page->text);
            for (uint32_t i = 0; i < part; ++i) static_cast<volatile char*>(page->text)[i] = char(data[k + i]);
            const auto m = zt::manage(svc::ManageOp::Stage, arg, (at + k) | uint64_t(part) << 32);
            if (m.result != svc::ManageResult::Ok) { for (uint32_t i = 0; i < m.size; ++i) if (size < cap - 2) text[size++] = m.text[i]; o.s("\n"); good = false; }
            k += part;
        }
        at += r.count;
    }
    api::close_reply done;
    zt::call<api::close>("z-fsd", {.file = f.file}, done);
    return good;
}
lister::Step lister::go(char* text, uint32_t cap, uint32_t& size) {
    Out o{text, cap, size};
    static api::list_reply a;
    if (what == What::Ls) {
        static api::list_request q;
        for (uint32_t k = 0; k < 8 && size + 600 < cap; ++k) {
            for (uint32_t i = 0; i < 256; ++i) q.path[i] = path[i];
            q.index = at;
            const auto c = zt::call<api::list>("z-fsd", q, a);
            if (c == zt::Called::Ok && a.result == api::RESULT_NOT_FOUND && (at || (path[0] == '/' && !path[1]))) {
                if (!at) o.s("沒有掛載的磁碟\n");
                return what = What::None, Step::Done;
            }
            if (c != zt::Called::Ok || a.result) {
                if (a.result == api::RESULT_KIND) o.s("這是檔案，不是資料夾。看內容用 cat");
                else if (a.result == api::RESULT_NOT_FOUND && !at) { // 空的資料夾，還是沒有這個資料夾
                    static api::open_request f;
                    api::open_reply r;
                    for (uint32_t i = 0; i < 256; ++i) f.path[i] = path[i];
                    zt::call<api::open>("z-fsd", f, r);
                    if (r.result == api::RESULT_KIND) { o.s("（空的）\n"); return what = What::None, Step::Done; }
                    o.s(problem(c, a.result));
                } else o.s(problem(c, a.result));
                o.s("\n");
                return what = What::None, Step::Failed;
            }
            if (a.date) date_text(o, a.date); else o.s("          ");
            char t[24];
            uint32_t n = 0;
            Out num{t, sizeof t, n};
            if (a.folder) num.s("資料夾"); else size_text(num, a.size);
            t[n] = 0;
            for (uint32_t w = words::width(t); w < 10; ++w) o.s(" ");
            o.s(t); o.s("  "); o.s(a.name); if (a.folder) o.s("/"); o.s("\n");
            ++at;
        }
        return Step::More;
    }
    if (what == What::Cat) {
        if (!file) {
            static api::open_request q;
            for (uint32_t i = 0; i < 256; ++i) q.path[i] = path[i];
            api::open_reply r;
            const auto c = zt::call<api::open>("z-fsd", q, r);
            if (c != zt::Called::Ok || r.result) { o.s(r.result == api::RESULT_KIND ? "這是資料夾。看裡面有什麼用 ls" : problem(c, r.result)); o.s("\n"); return what = What::None, Step::Failed; }
            file = r.file;
            total = r.size;
        }
        api::read_reply r;
        const auto c = zt::call<api::read>("z-fsd", {.file = file, .count = cap - 200, .offset = at}, r);
        if (c != zt::Called::Ok || r.result) { o.s("\n"); o.s(problem(c, r.result)); o.s("\n"); return stop(), Step::Failed; }
        const uint8_t* p = zt::call_data("z-fsd");
        for (uint32_t i = 0; i < r.count && i < cap - 200; ++i) {
            const uint8_t ch = p[i];
            if (!ch && !at) { o.n = 0; o.s("這不是文字檔（"); size_text(o, total); o.s("）\n"); return stop(), Step::Done; }
            if (ch != '\r') text[size++] = ch == '\n' || ch == '\t' || (ch >= ' ' && ch != 127) ? char(ch) : '?';
        }
        at += r.count;
        if (r.count && at < total) return Step::More;
        if (size && text[size - 1] != '\n') o.s("\n");
        return stop(), Step::Done;
    }
    if (what != What::Find) return Step::Done;
    static api::list_request q;
    for (uint32_t k = 0; k < 16 && size + 700 < cap; ++k) {
        Level& l = level[depth];
        path[l.length] = 0;
        for (uint32_t i = 0; i < 256; ++i) q.path[i] = i <= l.length ? path[i] : 0;
        if (!l.length) q.path[0] = '/';
        q.index = l.index;
        const auto c = zt::call<api::list>("z-fsd", q, a);
        if (c != zt::Called::Ok || a.result == api::RESULT_GONE) { o.s(problem(c, a.result)); o.s("\n"); return what = What::None, Step::Failed; }
        if (a.result) { // 這個資料夾看完了（或這裡壞了：跳過）
            if (!depth) {
                o.s(count ? "找到 " : "沒有找到。看過 "); number(o, count ? count : seen); o.s(count ? " 個\n" : " 個檔案\n");
                return what = What::None, Step::Done;
            }
            --depth;
            continue;
        }
        ++l.index;
        ++seen;
        uint32_t n = l.length;
        path[n++] = '/';
        for (const char* s = a.name; *s && n < 254; ++s) path[n++] = *s;
        path[n] = 0;
        char day[16];
        uint32_t dn = 0;
        Out d{day, sizeof day, dn};
        if (a.date) date_text(d, a.date);
        day[dn] = 0;
        if (l.length && (contains(a.name, about) || (a.date && contains(day, about)))) { ++count; o.s(path); if (a.folder) o.s("/"); o.s("\n"); }
        if (a.folder && depth < 15 && n < 240) level[++depth] = {0, uint16_t(n)};
    }
    return Step::More;
}
