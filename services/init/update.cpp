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
constexpr uint32_t kElfRoom = (kImagePages - 8) * kPage, kMapRoom = 4 * kPage; // 前面放 ELF，最後 32 KB 放 statemap 和排好的流程圖（.layout）
enum class Step : uint32_t { None, Swapping, Trying, Undoing };
struct Image { volatile uint32_t owner; uint32_t _pad; FileInfo elf, map, layout; Sha256 sum; }; // owner：哪一支在用（從 1 算起）；0 = 空的；kStaging = 正在收檔案
constexpr uint32_t kStaging = 0xFFFF;
constexpr uint8_t kNone = 0, kBoot = 1; // 第 k 塊是 k + 2
struct Images {
    Image image[kImages];
    volatile uint32_t made;                       // 前幾塊的記憶體切好了
    volatile uint32_t step, target;               // z-update 做到哪一步、哪一支
    volatile uint8_t old_file, new_file, _pad[2]; // 這一次換版：換之前、換之後用哪一份
    volatile uint32_t faults, since;              // 試用中當掉幾次；since：換上去以前是第幾代
    volatile uint32_t failed;                     // 上一次退回來了（給問結果的人）
    Sha256 agreed;                                // 問使用者時的那一份：動手以前再比一次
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

// 換上去、加進來以前就看得出來的問題。name = nullptr：哪一支都可以
const char* unfit(const char* name, Elf e) {
    uint64_t size = 0, at = 0;
    auto* i = static_cast<const svc::ServiceInfo*>(elf_section(e, ".zeton.service", &size));
    g_why = nullptr;
    if (!check_elf(e, 160)) return zh(g_why);
    if (!i || size < sizeof *i || i->magic != svc::kInfoMagic || i->name[31] || i->version[15]) return "這不是 Zeton 的服務";
    if (name && !eq(i->name, name)) return "這是別支服務的檔案";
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
    return messages_unfit(e);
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
        if (k < 0 || !staged_agreed() || unfit(g_services[target()].name, {memory(k), all().image[k].elf.size})) return result("error.file");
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
        all().image[k].sum = staged_sha();
        all().image[k].owner = uint32_t(id) + 1;
        if (all().before[id] != all().old_file) drop(all().before[id]); // 更舊的那一份不要了
        all().before[id] = all().old_file;
        all().now[id] = all().new_file;
        use(id, all().new_file);
        table().live[id] = 0;        // 除錯工具換的圖是給舊版的
        say_it(": trying the new version for 30 s");
        layouts_changed();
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
        layouts_changed();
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
    const uint32_t room = what == 'm' || what == 'l' ? kMapRoom : kElfRoom;
    if (!g_update.in("idle")) return "正在換另一支服務，等它試用完再試";
    if (!add_in("idle")) return "正在加入或移除另一支服務，等它做完再試";
    if (what != 'm' && what != 'l' && !at) {
        for (int i = 0; k < 0 && i < int(kImages); ++i) if (!all().image[i].owner) k = i;
        if (k < 0) return "換過的服務太多了，記憶體放不下。用 rollback 退回幾支、或用 remove 移除加入的，再試";
        if (!reach(k)) return "記憶體不夠";
        Image& m = all().image[k];
        m.owner = kStaging;
        Msg r;
        if (invoke(&r, image_slot(k) + 1, Method::GetPhys) != Status::Ok) return "記憶體不夠";
        m.elf = FileInfo{}; m.map = FileInfo{}; m.layout = FileInfo{};
        m.elf.phys = r.mr[0]; // 一整塊切開的，實體上連續
        m.map.phys = r.mr[0] + kElfRoom;
    }
    if (k < 0 || !reach(k)) return "檔案沒有從頭送";
    FileInfo& f = what == 'm' ? all().image[k].map : what == 'l' ? all().image[k].layout : all().image[k].elf;
    if (at != f.size || size > room - at) return at != f.size ? "檔案沒有照順序送" : "檔案太大";
    uint8_t* to = memory(k) + (what == 'm' ? kElfRoom : what == 'l' ? kElfRoom + kMapRoom : 0) + at;
    for (uint32_t i = 0; i < size; ++i) to[i] = uint8_t(from[i]);
    f.size = at + size;
    f.pages = uint32_t((f.size + kPage - 1) / kPage);
    return nullptr;
}
const char* staged_problem(int id) {
    const int k = staging();
    if (k < 0 || !reach(k)) return "沒有收到檔案";
    return unfit(g_services[id].name, {memory(k), all().image[k].elf.size});
}
const char* staged_unfit() {
    const int k = staging();
    if (k < 0 || !reach(k)) return "沒有收到檔案";
    return unfit(nullptr, {memory(k), all().image[k].elf.size});
}
const Sha256& staged_sha() {
    static Sha256 sum;
    const int k = staging();
    sum = k < 0 || !reach(k) ? Sha256{} : sha256(memory(k), size_t(all().image[k].elf.size), heartbeat);
    return sum;
}
uint64_t staged_code() { // 給 z-shell 帶回來的那個號碼只有 64 位元；整個 SHA-256 記在 agreed
    const Sha256& s = staged_sha();
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = v << 8 | s.b[i];
    return v | 1;
}
void staged_agree() { all().agreed = staged_sha(); }
bool staged_agreed() { return staging() >= 0 && staged_sha() == all().agreed; }
static const void* staged_section(const char* name, uint64_t* size) {
    const int k = staging();
    return k < 0 || !reach(k) ? nullptr : elf_section({memory(k), all().image[k].elf.size}, name, size);
}
bool staged_manifest(const char** text, uint64_t* size) { return (*text = static_cast<const char*>(staged_section(".zeton.manifest", size))) != nullptr; }
const char* staged_name() {
    uint64_t size = 0;
    auto* i = static_cast<const svc::ServiceInfo*>(staged_section(".zeton.service", &size));
    return i && size >= sizeof *i && !i->name[31] ? i->name : "";
}
uint64_t staged_size() { const int k = staging(); return k < 0 ? 0 : all().image[k].elf.size; }
bool image_take(int id) {
    const int k = staging();
    if (k < 0 || !reach(k)) return g_why = "the file is gone", false;
    image_free(id);
    all().image[k].sum = staged_sha();
    svc::fence();
    all().now[id] = uint8_t(k + 2);
    svc::fence();
    all().image[k].owner = uint32_t(id) + 1;
    use(id, uint8_t(k + 2));
    return true;
}
void image_free(int id) { // 換過版的話不只一份
    for (Image& m : all().image) if (m.owner == uint32_t(id) + 1) m.owner = 0;
    all().now[id] = 0;
    all().before[id] = 0;
}
bool image_layout(uint32_t k, uint32_t& frame) {
    const Image& m = all().image[k];
    if (all().made <= k || !m.owner || m.owner == kStaging || !m.layout.size) return false;
    frame = image_slot(int(k)) + 1 + (kElfRoom + kMapRoom) / uint32_t(kPage);
    return true;
}
bool image_same(const FileInfo* f) { // 開機檔的不查：那是核心從磁碟讀來的，唯讀
    for (int k = 0; k < int(kImages); ++k)
        if (f == &all().image[k].elf) return sha256(memory(k), size_t(f->size < kElfRoom ? f->size : kElfRoom), heartbeat) == all().image[k].sum;
    return true;
}
const char* zh(const char* why) {
    static const char* const words[][2] = {
        // 檔案（space.cpp）
        {"not a 64-bit ELF", "這不是程式檔（ELF）"}, {"for another CPU", "它是給別種 CPU 用的"}, {"not a static executable", "它不是靜態連結的程式"}, {"truncated", "檔案不完整，可能只抄到一半"},
        {"dynamically linked", "它要動態連結，這裡不支援"}, {"a segment is at a bad address", "它要放在不能用的位址"}, {"a segment is writable and executable", "它有一段又能寫又能執行，不安全"},
        {"too big", "程式太大，記憶體放不下"}, {"the entry point is not executable", "它的進入點不能執行"},
        // 清單（table.cpp）
        {"the manifest is not one <service>", "它帶的清單不是一筆 <service>"}, {"a service needs a z- name shorter than 32 and a priority from 1 to 60", "名稱要 z- 開頭、最長 31 個字，優先權是 1 到 59"},
        {"the name is in use", "已經有同名的服務"}, {"start is \"boot\" or \"invoke\"", "start 只能是 boot 或 invoke"}, {"<need device=… dma=…> is one device like \"virtio:2\" and 4K to 1M", "它要的裝置或 DMA 寫錯了"},
        {"<need> knows console, trace, klog, debug, screen, devices, pane, ps2 and states, for one service each, and scene", "它要的東西不認得，或已經給了別支服務"}, {"<manage user=…> is \"admin\" or \"guest\"", "<manage> 寫錯了"},
        {"<call to=…> must name another service", "它要叫（call）的服務不存在"}, {"<send to=…> must name another service", "它要送 event 的對象不存在"}, {"<send as=…> knows \"terminal\", once for one service", "<send as=…> 寫錯了"},
        {"<invoke to=…> must name a service with start=\"invoke\"", "它要叫起（invoke）的服務不存在，或不是用到才啟動的"}, {"only <need>, <invoke>, <send>, <call> and <manage> are supported inside <service>", "它帶的清單裡有看不懂的東西"},
        {"after=… must name services that start at boot", "after 寫的服務不存在"}, {"after=… goes in a circle", "after 繞了一圈"}, {"too many <send> (128 in all, 8 partners for one service)", "往來的對象太多（一支最多 8 個）"},
        {"too many <call> (16 in all, 4 for one service, 8 callers of one service)", "請求（call）的對象太多（一支最多叫 4 支、被 8 支叫）"}, {"<call> goes in a circle", "請求（call）繞了一圈，會互相等到誰都動不了"},
        {"at most 5 drivers, and <need device> goes with dma", "驅動太多（最多 5 支），或只寫了裝置沒寫 dma"}, {"<from service=…> must name another service, with send, call or invoke", "它要找它的服務不存在，或 <from> 寫錯了"},
        {"<from invoke> needs start=\"invoke\"", "要別人叫起（invoke）它，自己要寫 start=\"invoke\""},
        {"an added service cannot have that", "它要的東西只有開機清單能給（主控台、日誌、除錯、畫面、找裝置、管理者、終端機）"}, {"its priority is too high", "優先權太高：要比 z-debugd 低（最多 59）"}};
    for (const auto& w : words) if (eq(why, w[0])) return w[1];
    return why; // 沒列到的（XML 的錯誤）照原文
}
bool staged_chart(int id) { // reload
    const int k = staging();
    if (k < 0 || !reach(k) || all().image[k].elf.size > svc::kStagePages * kPage) return false;
    const bool ok = add_in("idle") && reload_chart(id, reinterpret_cast<const char*>(memory(k)), uint32_t(all().image[k].elf.size), nullptr);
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
    if (!g_update.in("idle") || !add_in("idle") || staging() < 0) return false;
    all().target = uint32_t(id);
    all().failed = 0;
    g_update.event("cmd.update");
    return g_update.in("trial");
}
bool rollback_possible(int id) { return add_in("idle") && all().before[id] != kNone && (g_update.in("idle") || (g_update.in("trial") && int(all().target) == id)); }
bool rollback_begin(int id) {
    if (!rollback_possible(id)) return false;
    all().target = uint32_t(id);
    all().old_file = uint8_t(all().before[id]);
    all().new_file = now_of(id);
    g_update.event("cmd.rollback");
    return true;
}

} // namespace zeton::zi
