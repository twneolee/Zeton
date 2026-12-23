// 主機端：跑一張圖，把 trace 一行一行印出來，和 JS 直譯器比對（J.A.R.V.I.S 的 emulator/tests/scxml-cpp.test.mjs）
//   run_chart <檔案.scxml> [事件…]      載入失敗：印「load error: …」，回傳 3
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <zeton/scxml/chart.h>
using namespace zeton::scxml;

int main(int argc, char** argv) {
    FILE* f = argc > 1 ? fopen(argv[1], "rb") : nullptr;
    if (!f) return 2;
    std::string text;
    char buf[4096];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f));) text.append(buf, n);
    fclose(f);
    std::vector<char> exact(text.begin(), text.end()); // 剛好這麼長：讀過頭 ASan 抓得到
    static uint8_t mem[1 << 20];
    Arena arena;
    arena.base = mem;
    arena.capacity = sizeof mem;
    static Chart* c = Chart::create(arena);
    Hooks h;
    h.trace = [](void*, int, Trace t, uint16_t a, uint16_t b, const char* s) {
        switch (t) {
        case Trace::Event: printf("event %s\n", s); break;
        case Trace::Transition: printf("transition %s %u\n", c->state_id(a) ? c->state_id(a) : "", b); break;
        case Trace::Enter: printf("enter %s\n", c->state_id(a) ? c->state_id(a) : ""); break;
        case Trace::Exit: printf("exit %s\n", c->state_id(a) ? c->state_id(a) : ""); break;
        case Trace::Invoke: printf("invoke %s\n", s); break;
        case Trace::Cancel: printf("cancel %s\n", s); break;
        default: break;
        }
    };
    h.on_invoke = [](void*, int, const char*, const char* type, const char* src) { printf("  src %s %s\n", type, src); };
    h.send = [](void*, int, const char* ev, const char* target) { printf("send %s %s\n", ev, target); };
    const char* err = nullptr;
    if (!c->load(exact.data(), exact.size(), arena, 0, h, &err)) { printf("load error: %s\n", err ? err : "?"); return 3; }
    c->start();
    for (int i = 2; i < argc; ++i) c->send(argv[i]);
    printf("active");
    for (int i = 0; i < c->state_count(); ++i)
        if (c->configuration() >> i & 1 && c->state_id(i)) printf(" %s", c->state_id(i));
    printf("\n");
}
