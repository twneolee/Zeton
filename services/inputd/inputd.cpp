// z-inputd — class inputd：z-inputd.scxml，鍵盤（階段二 §8.6）
//
// 每個鍵盤一份 z-keys。按的字都放進同一個終端機（和 z-shell 共用的那一頁），不經過圖。
// 按著哪些鍵只有這裡知道：這支當掉就全忘了，所以不會有鍵卡住。
#include "source.h"

ZT_CHART("z-inputd.scxml")

namespace {
constexpr int kKeyboards = 2; // P13 加上 USB 的
virtio_source g_virtio;
ps2_source g_ps2;
keys g_keys[kKeyboards];

// 美式鍵盤
constexpr char kPlain[] = "\0\0331234567890-=\177\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
constexpr char kShift[] = "\0\033!@#$%^&*()_+\177\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
static_assert(sizeof kPlain == 59 && sizeof kShift == 59 && kPlain[28] == '\r' && kPlain[30] == 'a' && kPlain[57] == ' ');
enum : uint16_t { kLeftCtrl = 29, kLeftShift = 42, kRightShift = 54, kLeftAlt = 56, kCaps = 58, kKeypadEnter = 96, kRightCtrl = 97, kKeypadSlash = 98, kRightAlt = 100 };
constexpr const char* special(uint16_t c) {
    switch (c) {
    case kKeypadEnter: return "\r";
    case kKeypadSlash: return "/";
    case 102: return "\033[H"; case 103: return "\033[A"; case 104: return "\033[5~"; case 105: return "\033[D"; case 106: return "\033[C";
    case 107: return "\033[F"; case 108: return "\033[B"; case 109: return "\033[6~"; case 111: return "\033[3~";
    default: return nullptr;
    }
}
bool g_caps = false;
uint16_t g_again = 0;       // 按住會重複的那個鍵；0 = 沒有
uint64_t g_again_at = 0;

bool down(uint16_t code) { for (const keys& k : g_keys) if (k.pressed(code)) return true; return false; }
void type(uint16_t code) {
    const zt::Terminal t = zt::terminal();
    if (!t.page) return;
    char one[2] = {};
    const char* s = special(code);
    if (!s && code < sizeof kPlain - 1) {
        char c = kPlain[code];
        const bool shift = down(kLeftShift) || down(kRightShift);
        if (shift != (g_caps && c >= 'a' && c <= 'z')) c = kShift[code];
        if (down(kLeftCtrl) || down(kRightCtrl)) c = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ? char(c & 0x1F) : 0;
        one[0] = c;
        s = one;
    }
    if (!s || !*s || down(kLeftAlt) || down(kRightAlt)) return;
    uint32_t n = 0;
    while (s[n]) ++n;
    svc::term_put(t.page->in, t.page->in_head, t.page->in_tail, s, n); // 滿了就不要：沒有人在收
    zt::wake(t.peer);
}
} // namespace

void on_key(uint16_t code, bool is_down) {
    if (code == g_again && !is_down) g_again = 0;
    if (!is_down) return;
    if (code == kCaps) { g_caps = !g_caps; return; }
    if (code == kLeftCtrl || code == kRightCtrl || code == kLeftShift || code == kRightShift || code == kLeftAlt || code == kRightAlt) return;
    type(code);
    g_again = code;
    g_again_at = sys::now() + source::ms(500);
}

class inputd {
    bool begun = false;
    static void recount() { // 少了一個
        bool some = false;
        for (const keys& k : g_keys) {
            if (k.usable()) return;
            some |= !k.settled();
        }
        zt::post(some ? "sources.lost" : "sources.none");
    }

  public:
    bool waiting_now = false;

    ZT_ENTER(inputd, waiting) {
        waiting_now = true;
        if (begun) return;
        begun = true;
        g_keys[0].open(g_virtio, "virtio");
        g_keys[1].open(g_ps2, "PS/2");
    }
    ZT_EXIT(inputd, waiting) { waiting_now = false; }
    ZT_ENTER(inputd, ready) { zt::timeout(30000); }
    ZT_ON(inputd, ready, timeout) { zt::timeout(30000); }
    ZT_ON(inputd, ready, source_lost) { recount(); }
    ZT_ON(inputd, ready, source_none) { recount(); }
    ZT_ENTER(inputd, absent) { zt::timeout(30000); }
    ZT_ON(inputd, absent, timeout) { zt::timeout(30000); }
};

static void look() {
    uint32_t pace = 1000;
    for (keys& k : g_keys) {
        k.tick();
        if (k.pace() < pace) pace = k.pace();
    }
    if (zt::self<inputd>().waiting_now) { // 都說完了，一個都沒有
        bool none = true;
        for (const keys& k : g_keys) none &= k.settled();
        if (none) { zt::self<inputd>().waiting_now = false; zt::post("sources.none"); }
    }
    if (g_again) {
        pace = pace < 10 ? pace : 10;
        if (sys::now() >= g_again_at) { type(g_again); g_again_at = sys::now() + source::ms(33); }
    }
    zt::poll(look, pace);
}
// 測試用：send z-inputd virtio.error／ps2.error，當作那個鍵盤壞了
static bool on_message(const char* ev, const svc::Body&) {
    const int k = zt::same(ev, "virtio.error") ? 0 : zt::same(ev, "ps2.error") ? 1 : -1;
    if (k >= 0) zt::post_to(g_keys[k].me, "device.error");
    return k >= 0;
}

int main() {
    if (const zt::Terminal t = zt::terminal(); t.page) t.page->input_only = 1;
    zt::on_message(on_message);
    zt::poll(look, 10);
    return zt::run<inputd>();
}
