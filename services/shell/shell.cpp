// z-shell — class shell：主圖 z-shell.scxml，還有沒有終端機可以用。每個終端機一份 z-session（session.cpp）
//
// 有哪些終端機看 services.xml 的 <send to="z-shell" as="terminal"/>：現在是 z-debugd 的序列埠，P6 起加上 z-inputd 的鍵盤
#include "shell.h"

ZT_CHART("z-shell.scxml")

namespace {
constexpr int kMax = 4; // CMakeLists.txt 的 SESSIONS
session g_sessions[kMax];
int g_count = 0;
} // namespace

class shell {
  public:
    ZT_ENTER(shell, waiting) {
        for (; g_count < kMax; ++g_count) // 只有第一次進來才開；之後每一份自己知道怎麼等
            if (const zt::Terminal t = zt::terminal(g_count); !t.page || !g_sessions[g_count].open(t)) break;
    }
    ZT_ENTER(shell, serving) {}
    ZT_ON(shell, serving, terminal_lost) {
        for (int i = 0; i < g_count; ++i) if (g_sessions[i].usable) return;
        zt::post("terminals.none");
    }
};

static void look() {
    bool busy = false;
    for (int i = 0; i < g_count; ++i) busy |= g_sessions[i].tick();
    zt::poll(look, busy ? 50 : 1000); // 閒著就少醒來，省電
}

int main() {
    zt::poll(look, 1000);
    return zt::run<shell>();
}
