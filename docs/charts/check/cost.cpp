// 走一次圖要多少指令、多久。用 valgrind 數指令（check/cost.sh），不含 state 自己的函式和飛行紀錄
#include <zeton/scxml/arena.h>
#include <zeton/scxml/chart.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <sstream>
#include <string>
#include <vector>
using namespace zeton::scxml;
struct Case { const char* name; const char* chart; std::vector<const char*> first, loop; };
const std::vector<Case> cases = {
    {"核心：快的 IPC（syscall、fast）", "trap", {}, {"syscall", "fast"}},
    {"核心：計時器中斷", "trap", {}, {"timer", "done", "done"}},
    {"不收的 event（丟掉）", "trap", {}, {"nothing.here"}},
    {"z-target：停一次再繼續", "z-target", {"watch.on", "done"}, {"service.trap", "service.held", "cmd.continue", "done"}},
    {"z-service：當掉到重啟好", "z-service", {"table.new", "deps.ready", "ready"}, {"fault", "target.done", "done", "ready"}},
    {"z-mailbox：一個命令", "z-mailbox", {}, {"host.event", "done", "done"}},
    {"z-shell：一行命令", "z-session", {"term.ready"}, {"line.ready", "done", "done", "done"}},
    {"z-nicd：拔線再插上", "z-nicd", {"done", "done", "done"}, {"wire.up", "wire.down"}},
    {"z-link：續租", "z-link", {"nicd.up", "use.dhcp", "dhcp.offer", "dhcp.ack", "done"}, {"lease.renew", "dhcp.ack"}},
};
int main(int argc, char** argv) {
    const std::string dir = argv[1];
    if (argc < 3) { for (size_t i = 0; i < cases.size(); ++i) printf("%zu\t%zu\t%s\n", i, cases[i].loop.size(), cases[i].name); return 0; }
    const Case& k = cases[atoi(argv[2])];
    const int rounds = atoi(argv[3]);
    std::ifstream f(dir + "/next/" + k.chart + ".scxml"); if (!f) f.open(dir + "/" + k.chart + ".scxml");
    std::stringstream b; b << f.rdbuf();
    const std::string text = b.str();
    static uint64_t mem[1 << 15];
    Arena a{reinterpret_cast<uint8_t*>(mem), sizeof mem, 0};
    Chart* c = new (a.alloc(sizeof(Chart), 16)) Chart();
    Hooks h;
    h.send = [](void*, int, const char*, const char*) {};
    h.on_enter = [](void*, int, const char*) {};
    const char* err = nullptr;
    if (!c->load(text.data(), text.size(), a, 0, h, &err)) { printf("%s\n", err); return 1; }
    c->start();
    for (auto e : k.first) c->send(e);
    const Mask before = c->configuration();
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < rounds; ++i) for (auto e : k.loop) c->send(e);
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
    if (c->configuration() != before) { printf("沒有回到原來的 state\n"); return 1; }
    printf("%.0f %zu\n", ns / rounds / double(k.loop.size()), a.used);
}
