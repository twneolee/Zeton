// Zeton z-init — class add：z-add.scxml（執行中加入、移除服務，階段二 §4.5）的程式全部在這裡
//
// 加入的服務記在共用的頁（Added）：先記「準備」再動手，全部裝好才啟動。備的每次醒來照著補，所以接手時已經知道有這一支；
// 主的做到一半死掉，接手的把那一支整個移除。每一步重做一次結果都一樣。
// 記憶體、頁框、端點跟著「第幾格」走，移除以後留給下一支用：加入、移除幾次，用量都一樣。
#include "init.h"

ZT_CHART("z-add.scxml")

namespace zeton::zi {

namespace {
const char* const kStates[] = {"adopt", "idle", "checking", "installing", "trial", "keeping", "detaching", "erasing", nullptr};
constexpr uint32_t kMaxAdded = kImages; // 每支都要放原檔
enum class Step : uint32_t { Empty, Preparing, Trying, Kept, Removing };
struct Added {
    volatile uint32_t step, serial; // serial：每次用都不一樣，另一隻才看得出換過人了
    uint32_t id, _pad;
    Service def;                    // 檔案的指標不算數：用哪一份原檔記在 update.cpp
    Grants grants;
};
struct Page {
    Added a[kMaxAdded];
    volatile uint32_t serial, target, failed, faults; // target：正在處理哪一筆；failed：上一次加入的又移除了
    volatile uint32_t burnt;        // 這幾塊 DMA 記憶體的裝置停不下來：到重開機都不能用
    char name[32];                  // 正在處理（或剛處理完）的那一支
};
static_assert(sizeof(Page) <= kPage);
Page& all() { return *reinterpret_cast<Page*>(kAddedVa); }
struct { uint32_t serial; int id; } g_mine[kMaxAdded]; // 我自己的清單已經照哪一次補上了
Service g_def;                      // 檢查好、等著裝上去的
Grants g_grants;

Step step_of(const Added& a) { const auto s = Step(a.step); return s > Step::Removing || a.id >= uint32_t(kMaxServices) ? Step::Empty : s; }
int record_of(int id) { for (uint32_t j = 0; j < kMaxAdded; ++j) if (step_of(all().a[j]) != Step::Empty && all().a[j].id == uint32_t(id)) return int(j); return -1; }
} // namespace

bool added_map() { return map_copy(g_own, 0, kAddedPage, kAddedVa, R | W); }
void added_sync(bool primary) {
    for (uint32_t j = 0; j < kMaxAdded; ++j) { // 先拿掉，再補上：同一格可能換了人
        const Added& a = all().a[j];
        if (!g_mine[j].serial || (step_of(a) != Step::Empty && a.serial == g_mine[j].serial)) continue;
        g_mine[j].serial = 0;
        service_withdraw(g_mine[j].id);
    }
    for (uint32_t j = 0; j < kMaxAdded; ++j) {
        const Added& a = all().a[j];
        if (g_mine[j].serial || step_of(a) == Step::Empty) continue;
        static Added copy; // 備的抄的時候，主的可能剛好又改了：對不起來就下次再說
        const uint32_t serial = a.serial;
        svc::fence();
        memcpy(&copy, &a, sizeof copy);
        svc::fence();
        if (a.serial != serial || step_of(a) == Step::Empty) continue;
        const int id = int(copy.id);
        while (g_count <= id) { // 中間空著的也要有：每一格都會有人看
            service_withdraw(g_count++);
            if (!service_mine(g_count - 1) || !life_open(g_count - 1)) break;
        }
        copy.def.elf = copy.def.statemap = copy.def.chart = nullptr;
        copy.def.name[31] = 0;
        g_services[id] = copy.def;
        service_grant(id, copy.grants);
        g_mine[j] = {serial, id};
        if (!service_mine(id) || !life_open(id)) Line().s("[z-init] #").d(uint64_t(g_me)).s(" cannot follow ").s(copy.def.name).s(": ").s(g_why).end();
        if (primary && !g_quiet) Line().s("[z-init] ").s(copy.def.name).s(" was added while running").end();
    }
}

class add {
    alignas(16) uint8_t heap[16 << 10];
    scxml::Arena arena;
    scxml::Chart* chart;
    bool busy, ready;                // ready：準備好過
    uint64_t deadline, left;         // left：停著給人看時，還剩多久
    uint32_t beats[kMaxServices];    // detaching：請它們放開時，主迴圈跑到第幾圈
    uint64_t asked, freed;           // detaching：請過了哪些、哪些放開了

    Added& rec() const { return all().a[all().target % kMaxAdded]; }
    void result(const char* ev) { scxml::api().raise(chart, ev); }
    void say_it(const char* what, const char* why = "") { if (!g_quiet) Line().s("[z-init] add: ").s(all().name).s(what).s(why).end(); }
    void note(Step s) {
        svc::fence();
        rec().step = uint32_t(s);
        svc::fence();
        if (table().add_poison != uint32_t(s) || s == Step::Empty) return;
        table().add_poison = 0;
        *reinterpret_cast<volatile int*>(g_info->magic - abi::kInitInfoMagic) = 1; // 測試：做到這裡就死
    }
    bool install() {
        const int id = free_service();
        if (id < 0) return g_why = "all 64 places are taken", false;
        g_services[id].user = g_def.user; // service_objects 要知道有沒有管理的那一頁
        const bool room = service_objects(id) && service_mine(id) && life_empty(id);
        g_services[id].user = 0;
        if (!room) return false;
        Added& a = rec();
        a.id = uint32_t(id);
        a.def = g_def;
        a.grants = g_grants;
        all().serial = all().serial + 1 ? all().serial + 1 : 1;
        a.serial = all().serial;
        note(Step::Preparing);
        added_sync(false);
        if (!link_service(id) || !driver_memory(id) || !image_take(id)) return false;
        debug_show(id);
        const uint64_t near = neighbors(id);
        for (int i = 0; i < g_count; ++i) if (near >> i & 1 && !attach(i, id)) return false;
        return true;
    }

  public:
    int id() const { return int(rec().id); }

    ZT_ENTER(add, adopt) {
        for (uint32_t j = 0; j < kMaxAdded; ++j) {
            const Step s = step_of(all().a[j]);
            if (s == Step::Empty || s == Step::Kept) continue;
            all().target = j;
            return result(s == Step::Preparing ? "add.preparing" : s == Step::Trying ? "add.trying" : "add.removing");
        }
        result("add.none");
    }
    ZT_ENTER(add, idle) { deadline = 0; }
    ZT_ENTER(add, checking) {
        uint32_t j = 0;
        while (j < kMaxAdded && step_of(all().a[j]) != Step::Empty) ++j;
        if (j == kMaxAdded || !staged_agreed() || add_problem(g_def, g_grants)) return result("error.file");
        all().target = j;
        all().faults = 0;
        all().failed = 0;
        for (int i = 0; i < 32; ++i) all().name[i] = g_def.name[i];
        result("done");
    }
    ZT_ENTER(add, installing) {
        if (install()) return result("done");
        say_it(": cannot add it: ", g_why);
        result("error.memory");
    }
    ZT_ENTER(add, trial) {
        note(Step::Trying);
        say_it(": added, trying it for 30 s");
        layouts_changed();
        ready = left = 0;
        deadline = now() + (table().fix_ms ? table().fix_ms * ms() : 30 * g_info->clock_hz);
    }
    ZT_ENTER(add, keeping) {
        note(Step::Kept);
        say_it(": keeping it until the next restart of the machine");
        result("done");
    }
    ZT_ENTER(add, detaching) {
        const Step was = step_of(rec());
        all().failed = was == Step::Preparing || was == Step::Trying || was == Step::Empty;
        if (was != Step::Empty) note(Step::Removing);
        deadline = now() + 5 * g_info->clock_hz;
        asked = freed = 0;
    }
    ZT_ENTER(add, erasing) {
        deadline = 0;
        if (step_of(rec()) != Step::Empty) {
            const int id = this->id();
            const uint64_t near = neighbors(id);
            for (int i = 0; i < g_count; ++i) if (near >> i & 1) detach(i, id);
            if (!driver_free(id)) all().burnt = all().burnt | 1u << g_services[id].dma_index;
            image_free(id);
            unlink_service(id);
            service_forget(id);
            note(Step::Empty);
            added_sync(false);
            if (!life_empty(id)) say_it(": its place cannot be used again: ", g_why);
            debug_show(id);
            layouts_changed();
        }
        say_it(all().failed ? ": taken out again, nothing else was touched" : ": removed");
        result("done");
    }

    bool load() {
        scxml::Hooks h;
        h.ctx = this;
        h.on_enter = [](void* self, int, const char* st) { zt::each_action("add", zt::On::Enter, st, nullptr, [&](const zt::Binding& b) { b.fn(self); }); };
        h.send = [](void* p, int, const char* ev, const char* to) {
            const add& a = *static_cast<add*>(p);
            if (!eq(to, "#_service") || step_of(a.rec()) == Step::Empty) return;
            if (!eq(ev, "cmd.start")) life_stop(a.id(), false);
            else if (!g_services[a.id()].on_invoke) life_start(a.id(), 0, 0); // 用到才啟動的：等人叫
        };
        const zt::ChartText& c = builtin_chart("z-add.scxml");
        arena = scxml::Arena{heap, sizeof heap, 0};
        g_why = "out of memory";
        chart = scxml::api().create(&arena);
        if (!chart || !scxml::api().load(chart, c.begin, size_t(c.end - c.begin), &arena, 0, &h, &g_why) || !has_states(chart, kStates, &g_why)) return false;
        own_chart(chart, c.begin, size_t(c.end - c.begin));
        return true;
    }
    void event(const char* ev) {
        if (!chart || !scxml::api().running(chart)) return;
        scxml::api().post(chart, ev);
        if (busy) return;
        busy = true;
        scxml::api().process(chart);
        busy = false;
    }
    void start() {
        if (scxml::api().running(chart)) return;
        busy = true;
        scxml::api().start(chart);
        scxml::api().process(chart);
        busy = false;
    }
    bool in(const char* st) const { return chart && scxml::api().is(chart, st); }
    bool is_ready() const { return in("trial") && (ready || g_services[id()].on_invoke); }
    void fault(int who) {
        if (!in("trial") || who != id()) return;
        if (table().e[who].state == State::Running) ready = true; // 一準備好就當掉：tick 還沒看到
        if (!ready) return event("error.start");
        all().faults = all().faults + 1;
        if (all().faults >= 3) event("limit");
    }
    void tick() {
        if (in("trial")) {
            if (life_in(id(), "running")) ready = true;
            if (life_in(id(), "held")) { if (!left) left = deadline > now() ? deadline - now() : 1; return; }
            if (left) { deadline = now() + left; left = 0; }
            if (now() >= deadline) event("timeout");
        } else if (in("detaching")) let_all_go();
    }

  private:
    // 往來的服務隨時可能正在讀寫共用的頁：先把它看得到的清單改掉，等它的主迴圈再跑完一整圈，才收回
    void let_all_go() {
        if (step_of(rec()) == Step::Empty) return event("done");
        const int id = this->id();
        if (!life_in(id, "off") && !life_in(id, "gave_up")) { life_stop(id, false); if (now() < deadline) return; }
        const uint64_t near = neighbors(id);
        bool wait = false;
        for (int i = 0; i < g_count; ++i) {
            if (!(near >> i & 1) || freed >> i & 1) continue;
            const uint32_t at = uint32_t(status_of(i).beats);
            if (!(asked >> i & 1)) { let_go(i, id); asked |= bit(i); beats[i] = at; }
            if (!built(i) || at - beats[i] >= 2) { freed |= bit(i); continue; }
            nudge(i);
            if (life_in(i, "held")) deadline = now() + 5 * g_info->clock_hz; // 停著給人看的：等人放開它
            wait = true;
        }
        if (!wait) return event("done");
        if (now() >= deadline) event("timeout");
    }
};
static add g_add;

bool add_init() { return g_add.load(); }
void add_start() { g_add.start(); }
void add_fault(int id) { g_add.fault(id); }
void add_tick() { g_add.tick(); }
bool add_in(const char* st) { return g_add.in(st); }
bool add_begin() {
    if (!g_add.in("idle") || !update_in("idle")) return false;
    all().failed = 1; // 沒走到 checking 的最後就是沒有加
    g_add.event("cmd.add");
    return !g_add.in("idle");
}
bool is_added(int id) { return record_of(id) >= 0; }
bool remove_begin(int id) {
    const int j = record_of(id);
    if (j < 0 || !update_in("idle") || !(g_add.in("idle") || (g_add.in("trial") && g_add.id() == id))) return false;
    all().target = uint32_t(j);
    for (int i = 0; i < 32; ++i) all().name[i] = g_services[id].name[i];
    g_add.event("cmd.remove");
    return true;
}
int add_target() { return g_add.id(); }
const char* add_name() { return all().name; }
bool add_failed() { return all().failed; }
bool add_ready() { return g_add.is_ready() || (g_add.in("idle") && !all().failed); }

const char* add_problem(Service& s, Grants& g) {
    const char* text;
    const char* why = nullptr;
    uint64_t size = 0;
    if (const char* no = staged_unfit()) return no;
    if (!staged_manifest(&text, &size) || !size) return "它沒有帶清單（建置時要寫 MANIFEST），不知道它要哪些權限";
    uint32_t used = 0;
    for (const Added& a : all().a) used += step_of(a) != Step::Empty;
    if (used == kMaxAdded) return "已經加入 8 支了，先用 remove 移除不用的";
    const int count = g_count, id = free_service();
    if (id < 0) return "服務已經滿 64 支了";
    const bool ok = read_added(text, size_t(size), id, all().burnt, g, &why);
    s = g_services[id];
    service_withdraw(id); // 只是試試看，恢復原狀
    g_count = count;
    if (!ok) return zh(why);
    if (!eq(s.name, staged_name())) return "清單上的名稱和檔案裡的不一樣";
    if (s.device[0]) { // 有這種裝置，而且沒有人在用
        bool have = false, spare = false;
        for (uint32_t i = 0; i < device_count(); ++i) if (eq(device_at(i).kind, s.device)) { have = true; spare |= device_owner(i) < 0; }
        if (!spare) return have ? "它要的裝置已經給別支服務用了" : "這台電腦沒有它要的裝置";
    }
    return nullptr;
}

} // namespace zeton::zi
