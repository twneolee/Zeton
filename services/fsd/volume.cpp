// z-fsd — class volume：z-volume.scxml，一個分區
#include "fsd.h"

ZT_CHART("z-volume.scxml")

void volume::found(::disk* d, const fat::Part& p) {
    if (session < 0) session = zt::open("z-volume.scxml", this);
    if (session < 0) { zt::log("no room for another partition"); return; }
    on = d;
    part = p;
    zt::post_to(session, "volume.found");
}
void volume::gone() { zt::post_to(session, "volume.gone"); }
void volume::again() { if (waiting && zt::in(session, "checking")) check(); }

void volume::check() {
    const auto tell = [this](const char* ev) { zt::acting() == session ? zt::post(ev) : zt::post_to(session, ev); };
    waiting = false;
    switch (fs.mount(on->source(), part)) {
    case fat::Status::Ok: return tell(fs.dirty() ? "volume.dirty" : "done");
    case fat::Status::Gone:
        if (on->failed) { why = "it cannot be read"; return tell("error.damaged"); }
        waiting = true;
        return on->lost();
    case fat::Status::Format: why = "not a FAT32 file system"; return tell("error.format");
    default: why = "the file system is damaged"; return tell("error.damaged");
    }
}
void volume::repairing() { zt::post("done"); } // 只給讀：不動它。寫入（P12）才要收拾
void volume::release() {
    if (mount[0]) ++round;                  // 開著的檔案從此回錯誤
    mount[0] = 0;
    ::files().retry();                        // 等著它的請求也有答案了
}
void volume::mounted() {
    auto taken = [](const char* n) { for (const volume& v : ::files().volumes) if (zt::same(v.mount, n)) return true; return false; };
    auto is = [&](const char* n) { for (int i = 0;; ++i) { const char c = part.name[i]; if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != n[i]) return false; if (!c) return true; } };
    if (!mount[0]) {
        char name[12] = "vol1";
        if (part.esp && !taken("boot")) { name[0] = 'b'; name[1] = name[2] = 'o'; name[3] = 't'; }
        else if (is("data") && !taken("data")) { name[0] = 'd'; name[1] = 'a'; name[2] = 't'; name[3] = 'a'; }
        else while (taken(name)) ++name[3]; // 最多 8 個分區：一位數就夠
        for (int i = 0; i < 12; ++i) mount[i] = name[i];
    }
    ++round;
    char line[80];
    size_t n = 0;
    const char* const words[] = {"/", mount, " is mounted, read only: ", part.name[0] ? part.name : fs.label()};
    for (const char* s : words) while (*s && n < sizeof line - 1) line[n++] = *s++;
    line[n] = 0;
    zt::log(line);
}
void volume::unmounting() { release(); zt::post("done"); } // 只給讀：沒有要寫完的
void volume::rejected() { zt::log(why); }
