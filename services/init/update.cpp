// Zeton z-init — class update：z-update.scxml（服務換版，階段二 §4.4）的程式全部在這裡
//
// 新版的原檔由 z-shell 從 z-fsd 讀來，一段一段交給管理端點（stage），整份到齊才檢查、才停舊的：所以 z-fsd、z-blkd 自己也能換。
// 原檔放在服務外面的幾塊固定記憶體（kImages），用哪一塊記在共用的頁：先記再動手，做到一半換人，接手的一律用舊檔。
// 換上去的只在記憶體裡：重開機就回到磁碟上的版本。
#include "init.h"

ZT_CHART("z-update.scxml")

namespace zeton::zi {

namespace {
const char* const kStates[] = {"adopt", "idle", "check", "swap", "trial", "keep", "rollback", nullptr};
constexpr uint32_t kElfRoom = (kImagePages - 8) * kPage, kMapRoom = 8 * kPage; // 前面放 ELF，最後 32 KB 放 statemap
enum class Step : uint32_t { None, Swapping, Trying, Undoing };
struct Image { volatile uint32_t owner; uint32_t _pad; FileInfo elf, map; }; // owner：哪一支在用（從 1 算起）；0 = 空的；kStaging = 正在收檔案
constexpr uint32_t kStaging = 0xFFFF;
constexpr uint8_t kNone = 0, kBoot = 1; // 第 k 塊是 k + 2
struct Images {
    Image image[kImages];
    volatile uint32_t made;                       // 前幾塊的記憶體切好了
    volatile uint32_t step, target;               // z-update 做到哪一步、哪一支
    volatile uint8_t old_file, new_file, _pad[2]; // 這一次換版：換之前、換之後用哪一份
    volatile uint32_t faults, since;              // 試用中當掉幾次；since：換上去以前是第幾代
    volatile uint32_t failed;                     // 上一次退回來了（給問結果的人）
    volatile uint8_t now[kMaxServices], before[kMaxServices]; // 現在用哪一份（0 = 開機檔）、留著哪一份舊的（kNone = 沒有）
};
static_assert(sizeof(Images) <= kPage);
Images& all() { return *reinterpret_cast<Images*>(kImageTableVa); }
uint8_t* memory(int k) { return reinterpret_cast<uint8_t*>(kImageVa + uint64_t(k) * kImagePages * kPage); }
uint32_t image_slot(int k) { return kImage + uint32_t(k) * (1 + kImagePages); }

bool reach(int k) { // 記憶體用到才切；對映只有主的那隻要（換人時跟著前一隻的位址空間消失）
    static bool mapped[kImages];
    const uint32_t slot = image_slot(k);
    if (all().made <= uint32_t(k)) {
        call(kSelf, Method::Delete, slot); // 前一隻可能死在中間
        if (!make({0, biggest_ram(), 0, 0}, Type::Untyped, kImageBits, slot) || call(slot, Method::Retype, Type::Frame, 12, kSelf, slot + 1, kImagePages) != Status::Ok) return g_why = "no memory for the new version", false;
        svc::fence();
        all().made = uint32_t(k) + 1;
    }
    if (mapped[k]) return true;
    for (uint32_t i = 0; i < kImagePages; ++i) if (!map(g_own, slot + 1 + i, kImageVa + (uint64_t(k) * kImagePages + i) * kPage, R | W)) return false;
    return mapped[k] = true;
}
int staging() { for (int k = 0; k < int(kImages); ++k) if (all().image[k].owner == kStaging) return k; return -1; }
void drop(uint8_t file) { if (file > kBoot) all().image[file - 2].owner = 0; }
void use(int id, uint8_t file) { // 這支服務從現在起用哪一份原檔
    Service& s = g_services[id];
    if (file > kBoot && reach(file - 2)) {
        Image& m = all().image[file - 2];
        s.elf = &m.elf;
        s.statemap = m.map.size ? &m.map : nullptr;
    } else service_boot_files(id);
}
uint8_t now_of(int id) { return all().now[id] ? uint8_t(all().now[id]) : kBoot; }

// 舊的還在跑時就看得出來的問題
const char* unfit(int id, Elf e) {
    const Service& s = g_services[id];
    uint64_t size = 0, at = 0;
    auto* i = static_cast<const svc::ServiceInfo*>(elf_section(e, ".zeton.service", &size));
    g_why = nullptr;
    if (!check_elf(e, 160)) return g_why;
    if (!i || size < sizeof *i || i->magic != svc::kInfoMagic || i->name[31] || i->version[15]) return "這不是 Zeton 的服務";
    if (!eq(i->name, s.name)) return "這是別支服務的檔案";
    if (i->abi != svc::kAbiVersion || i->ring != svc::kRingVersion || i->interpreter != scxml::api().version) return "它是給別版的系統用的（介面版本不同）";
    if (!main_chart(e, &at, &size)) return "裡面沒有狀態圖";
    alignas(16) static uint8_t heap[64 << 10];
    static scxml::Hooks hooks;
    hooks.on_invoke = [](void*, int, const char*, const char*, const char*) {};
    scxml::Arena arena{heap, sizeof heap, 0};
    const char* why = nullptr;
    scxml::Chart* c = scxml::api().create(&arena);
    if (!c || !scxml::api().load(c, reinterpret_cast<const char*>(e.p) + at, size_t(size), &arena, 0, &hooks, &why)) return "裡面的狀態圖讀不懂";
    if (missing_state(e, c)) return "裡面的狀態圖和程式對不起來";
    return nullptr;
}
} // namespace

class update {
    alignas(16) uint8_t heap[16 << 10];
    scxml::Arena arena;
    scxml::Chart* chart;
    bool busy, ready;                // ready：新版準備好過
    uint64_t deadline, left;         // left：停著給人看時，還剩多久

    int target() const { return int(all().target); }
    void result(const char* ev) { scxml::api().raise(chart, ev); }
    void say_it(const char* what) { Line().s("[z-init] update: ").s(g_services[target()].name).s(what).end(); }
    void note(Step s) { svc::fence(); all().step = uint32_t(s); svc::fence(); }

  public:
    ZT_ENTER(update, adopt) {
        const auto step = Step(all().step);
        if (step == Step::None || step > Step::Undoing || all().target >= uint32_t(g_count)) return result("update.none");
        result(step == Step::Swapping ? "update.swapping" : step == Step::Trying ? "update.trying" : "update.undoing");
    }
    ZT_ENTER(update, idle) { deadline = 0; note(Step::None); }
    ZT_ENTER(update, check) {        // 問同意時檢查過一次；中間可能又換過
        const int k = staging();
        if (k < 0 || unfit(target(), {memory(k), all().image[k].elf.size})) return result("error.file");
        result("done");
    }
    ZT_ENTER(update, swap) {
        const int k = staging(), id = target();
        all().old_file = now_of(id);
        all().new_file = uint8_t(k + 2);
        all().since = table().e[id].generation;
        all().faults = 0;
        all().failed = 0;
        note(Step::Swapping);
        all().image[k].owner = uint32_t(id) + 1;
        if (all().before[id] != all().old_file) drop(all().before[id]); // 更舊的那一份不要了
        all().before[id] = all().old_file;
        all().now[id] = all().new_file;
        use(id, all().new_file);
        table().live[id] = 0;        // 除錯工具換的圖是給舊版的
        say_it(": trying the new version for 30 s");
        result("done");
    }
    ZT_ENTER(update, trial) {
        note(Step::Trying);
        ready = left = 0;
        deadline = now() + 30 * g_info->clock_hz;
    }
    ZT_ENTER(update, keep) { say_it(": 30 s passed, keeping the new version"); result("done"); }
    ZT_ENTER(update, rollback) {
        const int id = target();
        const uint8_t bad = all().new_file;
        deadline = 0;
        note(Step::Undoing);
        all().now[id] = all().old_file;
        all().before[id] = kNone;
        use(id, all().old_file);
        if (bad != all().old_file) drop(bad); // 它重啟時才放掉舊的記憶體：原檔只有載入時才讀，現在就可以給別人
        all().failed = 1;
        say_it(": back to the previous version");
        result("done");
    }

    bool load() {
        scxml::Hooks h;
        h.ctx = this;
        h.on_enter = [](void* self, int, const char* st) { zt::each_action("update", zt::On::Enter, st, nullptr, [&](const zt::Binding& b) { b.fn(self); }); };
        h.send = [](void* p, int, const char*, const char* to) { if (eq(to, "#_service")) restart(static_cast<update*>(p)->target()); };
        const zt::ChartText& c = builtin_chart("z-update.scxml");
        arena = scxml::Arena{heap, sizeof heap, 0};
        g_why = "out of memory";
        chart = scxml::api().create(&arena);
        return chart && scxml::api().load(chart, c.begin, size_t(c.end - c.begin), &arena, 0, &h, &g_why) && has_states(chart, kStates, &g_why);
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
    void fault(int id) {
        if ((!in("trial") && !in("swap")) || id != target()) return;
        if (table().e[id].state == State::Running) ready = true; // 一準備好就當掉：tick 還沒看到
        if (!ready) return event("error.start");
        all().faults = all().faults + 1;
        if (all().faults >= 3) event("limit");
    }
    void tick() {
        if (!in("trial")) return;
        if (life_in(target(), "running") && table().e[target()].generation > all().since) ready = true;
        if (life_in(target(), "held")) { if (!left) left = deadline > now() ? deadline - now() : 1; return; }
        if (left) { deadline = now() + left; left = 0; }
        if (now() >= deadline) event("timeout");
    }
};
static update g_update;

bool update_init() { return g_update.load(); }
void update_start() { g_update.start(); }
void update_fault(int id) { g_update.fault(id); }
void update_tick() { g_update.tick(); }
bool update_in(const char* st) { return g_update.in(st); }
bool update_failed() { return all().failed; }
bool update_ready(int id) { return int(all().target) == id && g_update.in("trial") && life_in(id, "running") && table().e[id].generation > all().since; }
int update_target() { return int(all().target); }

void images_apply() { for (int id = 0; id < g_count; ++id) if (all().now[id] > kBoot) use(id, uint8_t(all().now[id])); }
bool images_map() { return map_copy(g_own, 0, kImageTable, kImageTableVa, R | W); }
const uint8_t* image_data(const FileInfo* f) { // 不是這裡的 = nullptr
    for (int k = 0; k < int(kImages); ++k) {
        if (f == &all().image[k].elf) return memory(k);
        if (f == &all().image[k].map) return memory(k) + kElfRoom;
    }
    return nullptr;
}

// ---- 收檔案。what：'e' ELF、'm' statemap、'c' 狀態圖（和 ELF 用同一塊）。at = 0 是重新開始 ----
const char* stage(char what, uint32_t at, const volatile char* from, uint32_t size) {
    int k = staging();
    const uint32_t room = what == 'm' ? kMapRoom : kElfRoom;
    if (!g_update.in("idle")) return "正在換另一支服務，等它試用完再試";
    if (what != 'm' && !at) {
        for (int i = 0; k < 0 && i < int(kImages); ++i) if (!all().image[i].owner) k = i;
        if (k < 0) return "換過的服務太多了，記憶體放不下。用 rollback 退回幾支再試";
        if (!reach(k)) return "記憶體不夠";
        Image& m = all().image[k];
        m.owner = kStaging;
        Msg r;
        if (invoke(&r, image_slot(k) + 1, Method::GetPhys) != Status::Ok) return "記憶體不夠";
        m.elf = FileInfo{}; m.map = FileInfo{};
        m.elf.phys = r.mr[0]; // 一整塊切開的，實體上連續
        m.map.phys = r.mr[0] + kElfRoom;
    }
    if (k < 0 || !reach(k)) return "檔案沒有從頭送";
    FileInfo& f = what == 'm' ? all().image[k].map : all().image[k].elf;
    if (at != f.size || size > room - at) return at != f.size ? "檔案沒有照順序送" : "檔案太大";
    uint8_t* to = memory(k) + (what == 'm' ? kElfRoom : 0) + at;
    for (uint32_t i = 0; i < size; ++i) to[i] = uint8_t(from[i]);
    f.size = at + size;
    f.pages = uint32_t((f.size + kPage - 1) / kPage);
    return nullptr;
}
const char* staged_problem(int id) {
    const int k = staging();
    if (k < 0 || !reach(k)) return "沒有收到檔案";
    return unfit(id, {memory(k), all().image[k].elf.size});
}
uint32_t staged_sum() { // 同意的是這一份：內容變了要重問
    const int k = staging();
    if (k < 0 || !reach(k)) return 0;
    uint32_t h = 2166136261u;
    for (uint64_t i = 0; i < all().image[k].elf.size; ++i) h = (h ^ memory(k)[i]) * 16777619u;
    return h;
}
bool staged_chart(int id) { // reload
    const int k = staging();
    if (k < 0 || !reach(k) || all().image[k].elf.size > svc::kStagePages * kPage) return false;
    const bool ok = reload_chart(id, reinterpret_cast<const char*>(memory(k)), uint32_t(all().image[k].elf.size), nullptr);
    all().image[k].owner = 0;
    return ok;
}
const char* version_of(int id, bool staged) {
    const int k = staged ? staging() : -1;
    uint64_t size = 0;
    const FileInfo* f = staged ? k < 0 ? nullptr : &all().image[k].elf : g_services[id].elf;
    if (!f) return "?";
    auto* i = static_cast<const svc::ServiceInfo*>(elf_section({file_data(f), f->size}, ".zeton.service", &size));
    return i && size >= sizeof *i && !i->version[15] ? i->version : "?";
}
bool update_begin(int id) {
    if (!g_update.in("idle") || staging() < 0) return false;
    all().target = uint32_t(id);
    all().failed = 0;
    g_update.event("cmd.update");
    return g_update.in("trial");
}
bool rollback_possible(int id) { return all().before[id] != kNone && (g_update.in("idle") || (g_update.in("trial") && int(all().target) == id)); }
bool rollback_begin(int id) {
    if (!rollback_possible(id)) return false;
    all().target = uint32_t(id);
    all().old_file = uint8_t(all().before[id]);
    all().new_file = now_of(id);
    g_update.event("cmd.rollback");
    return true;
}

} // namespace zeton::zi
