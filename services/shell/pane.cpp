// z-shell 的 class pane：只有鍵盤的終端機，把要印的字畫到螢幕下半的文字頁（階段二 §9.1）。不是圖，也不送 event
//
// 序列埠那邊由 z-debugd 印；鍵盤沒有人替它印，所以這裡代替終端機：收 Term 裡要印的字、折行、往上捲，最下面是正在打的那一行。
// 真的畫上去的是 z-gfx（它不在時是 z-init），這裡只寫字。
#include "shell.h"

static text::Page& page() { return *reinterpret_cast<text::Page*>(svc::kPaneVa); }

bool pane::open(svc::Term* t) {
    if (!zt::has_pane() || page().magic != text::Page::kMagic) return false; // 沒有畫面
    term = t;
    page().lower = 0;
    return true;
}
void pane::newline() {
    lines[at % kLines][n] = 0;
    ++at;
    n = width = 0;
    lines[at % kLines][0] = 0;
    dirty = true;
}
void pane::put(const char* s, uint32_t bytes, uint32_t w) {
    if (width + w > page().cols) newline();
    if (n + bytes >= sizeof lines[0]) return;
    for (uint32_t i = 0; i < bytes; ++i) lines[at % kLines][n++] = s[i];
    lines[at % kLines][n] = 0;
    width += w;
    dirty = true;
}
void pane::draw(bool usable) {
    if (!term) return;
    if (page().lower != uint32_t(usable)) page().lower = usable; // z-init 看到就讓出下半
    for (int c; (c = svc::term_get(term->out, term->out_head, term->out_tail)) >= 0;) {
        const uint32_t code = coming.take(uint8_t(c));
        if (code == words::Utf8::kMore) continue;
        if (code == '\n') newline();
        else if (code == '\t') do put(" ", 1, 1); while (width % 8);
        else if (code == words::Utf8::kBad || code < ' ' || code == 127) { if (code != '\r') put("?", 1, 1); }
        else if (words::width(code)) put(coming.b, coming.n, code < 0x80 ? 1 : 2); // 文字頁上不是英文的都占兩格
    }
    if (term->line_seq != seen) { seen = term->line_seq; dirty = true; }
    if (!dirty) return;
    dirty = false;
    const uint32_t rows = page().rows < text::kRows ? page().rows : text::kRows;
    if (!rows) return;
    char typing[sizeof term->line + 2]; // 正在打的那一行：接在印到一半的字後面（通常是空的），最後畫游標
    uint32_t k = 0;
    for (; k < term->line_len && k < sizeof term->line; ++k) typing[k] = term->line[k];
    if (k) typing[k++] = '_';
    typing[k] = 0;
    const uint32_t first = at + 1 > rows ? at + 1 - rows : 0; // 第 at 行在最下面
    for (uint32_t r = 0; r < rows; ++r) {
        const uint32_t i = first + r;
        const bool last = i == at;
        const char* s = i > at || at - i >= kLines ? "" : lines[i % kLines];
        text::put(page(), r, last && k && !n ? typing : s, last && k ? text::kGood : text::kText);
    }
}
