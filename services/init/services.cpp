// Zeton z-init — 服務的建立、回收、故障訊息、<invoke>，和主的主迴圈。每支服務現在該做什麼由 service.cpp 的圖決定
#include "init.h"

namespace zeton::zi {

bool g_quiet = false;
LastFault g_last;
uint32_t g_broken = 0;

namespace {
uint64_t g_period = 0; // 計時器，單位是時鐘

Entry& entry(int id) { return table().e[id]; }
template <class T> T& outside(int id, int page) { return *reinterpret_cast<T*>(kOutsideVa + uint64_t(id) * 0x10000 + uint64_t(page) * kPage); }

void clear_page(void* p) { memset(p, 0, kPage); }
void ring_bell(uint32_t slot) { Msg m; m.mr[0] = 1; ipc(Op::Send, slot, m); }

bool push_to(int id, svc::RingOp op, const svc::Body& body, const char* name) {
    if (!svc::push(to_service(id), op, body, name)) return false;
    ring_bell(base(id) + kServiceNote);
    return true;
}
} // namespace
// 第 k 個往來對象是誰：照編號順序。-1 = 沒有了
static int partner(int id, uint32_t k) {
    for (int i = 0; i < g_count; ++i)
        if (partners(id, i) && !k--) return i;
    return -1;
}
static uint32_t presence(int id) {
    const Entry& e = entry(id);
    return e.generation << 1 | ((e.state == State::Running || e.state == State::Held) && e.phase == Phase::None);
}
void publish(int id) {
    for (int p = 0; p < g_count; ++p) {
        if (!partners(p, id)) continue;
        uint32_t k = 0;
        for (int i = 0; i < id; ++i) k += partners(p, i);
        volatile uint32_t& at = debug_of(p).peers[k];
        if (at == presence(id)) continue;
        at = presence(id);
        svc::fence();
        ring_bell(base(p) + kServiceNote);
    }
    const uint64_t in = callers_of(id), out = g_services[id].may_call; // <call> 的兩邊也要知道對方在不在
    for (int p = 0; p < g_count; ++p) {
        auto set = [&](volatile uint32_t& at) { if (at != presence(id)) { at = presence(id); svc::fence(); ring_bell(base(p) + kServiceNote); } };
        const uint64_t before = bit(id) - 1;
        if (in >> p & 1) set(debug_of(p).calls[__builtin_popcountll(g_services[p].may_call & before)]);
        if (out >> p & 1) set(debug_of(p).clients[__builtin_popcountll(callers_of(p) & before)]);
    }
}
void tell_owner(int owner, svc::RingOp op, int handle) {
    if (owner) push_to(owner - 1, op, svc::number(uint64_t(handle)), nullptr);
}

uint32_t service_pages(int id) {
    uint32_t n = 0;
    for (uint32_t i = kOwn; i < kSlotsPer; ++i) n += reinterpret_cast<const uint32_t*>(kWhereVa)[uint32_t(id) * kSlotsPer + i] != 0;
    return n;
}
static uint32_t* where_of(int id) { return reinterpret_cast<uint32_t*>(kWhereVa) + uint32_t(id) * kSlotsPer; }

// ---- z-debugd 要的：序列埠、核心日誌、trace 裝置、大家的狀態頁和飛行紀錄 ----
int service_needing(uint8_t need) {
    for (int i = 0; i < g_count; ++i) {
        const Entry& e = entry(i);
        if (g_services[i].need & need && e.phase == Phase::None && (e.state == State::Starting || e.state == State::Running || e.state == State::Held)) return i;
    }
    return -1;
}
int find_need(uint8_t need) {
    for (int i = 0; i < g_count; ++i) if (g_services[i].need & need) return i;
    return -1;
}
int console_owner() { return g_info->console_kind ? service_needing(kNeedConsole) : -1; }
static void debug_take_back(int id) {
    if (!(g_services[id].need & kNeedDebugd)) return;
    if (g_services[id].need & kNeedDebug) { // 先清掉它留下的命令：不然剛放開的服務又會被舊的 target.hold 停住，沒有人會叫它繼續
        svc::skip_all(from_service(id));
        life_debugd_gone(id);
        call(kSelf, Method::Delete, kDebugCopy); // 窗口
    }
    for (uint32_t i = 0; i < kDebugCopies; ++i) call(kSelf, Method::Delete, kDebugCopy + i);
    if (g_services[id].need & kNeedConsole) {
        klog().taken = 0;
        Msg m;
        raw(Op::DebugPutc, 0, m); // 核心把它還沒印的印完
        call(kIrq, Method::IrqBind, kNote, kSigConsole);
        call(kIrq, Method::IrqAck);
    }
}
// ---- 除錯工具換上的狀態圖（DebugOp::Reload）----
// 直譯器的字串直接指著原文，所以跑著的時候不能改：先記在 g_pending，它停下來、重建的時候才抄進去
static struct { int id; uint32_t size; } g_pending = {-1, 0};
static char g_pending_text[svc::kStagePages * kPage];
static uint32_t live_slot(int id) { return kLive + uint32_t(id) * kLiveEach; }
static uint64_t live_phys(int id) { // 切自同一塊 Untyped，所以實體上連續
    Msg r;
    return invoke(&r, live_slot(id) + 1, Method::GetPhys) == Status::Ok ? r.mr[0] : 0;
}
static bool live_install(int id) {
    if (g_pending.id != id) return true;
    g_pending.id = -1;
    const uint32_t slot = live_slot(id);
    Msg r;
    if (invoke(&r, slot + 1, Method::GetPhys) != Status::Ok) {
        const Space shared{0, kSharedUt, 0, 0};
        if (!make(shared, Type::Untyped, 15, slot) || call(slot, Method::Retype, Type::Frame, 12, kSelf, slot + 1, svc::kStagePages) != Status::Ok) return g_why = "no memory for the new chart", false;
    }
    static_assert(svc::kStagePages * kPage == 1 << 15);
    for (uint32_t i = 0; i < svc::kStagePages; ++i) {
        if (!map(g_own, slot + 1 + i, kTempVa, R | W)) return false;
        memcpy(reinterpret_cast<void*>(kTempVa), g_pending_text + i * kPage, kPage);
        if (call(g_own.space, Method::Unmap, slot + 1 + i) != Status::Ok) return false;
    }
    table().live[id] = g_pending.size;
    table().builtin = table().builtin & ~(bit(id)); // 新的圖：以前試過的不算數
    table().tried = table().tried & ~(bit(id));
    return true;
}
bool has_chart(int id) { return table().live[id] || g_services[id].chart; }
bool reload_chart(int id, const char* text, uint32_t size, uint64_t* phys) {
    const Service& s = g_services[id];
    uint64_t at = 0, len = 0;
    if (!size || size >= sizeof g_pending_text || !s.elf || !main_chart({file_data(s.elf), s.elf->size}, &at, &len)) return false;
    g_pending.id = -1;
    memset(g_pending_text, 0, sizeof g_pending_text);
    memcpy(g_pending_text, text, size); // 先抄出來再檢查：對方可能還在改
    alignas(16) static uint8_t heap[64 << 10];
    static scxml::Hooks hooks;
    hooks.on_invoke = [](void*, int, const char*, const char*, const char*) {};
    char name[2][48] = {};
    for (int k = 0; k < 2; ++k) { // 讀得懂，而且和內建的同一個名稱
        scxml::Arena arena{heap, sizeof heap, 0};
        const char* why = nullptr;
        scxml::Chart* c = scxml::api().create(&arena);
        const char* src = k ? reinterpret_cast<const char*>(file_data(s.elf)) + at : g_pending_text;
        if (!c || !scxml::api().load(c, src, k ? size_t(len) : size, &arena, 0, &hooks, &why)) { Line().s("[z-init] ").s(s.name).s(": the new chart is not usable: ").s(why ? why : "?").end(); return false; }
        if (const char* st = k ? nullptr : missing_state({file_data(s.elf), s.elf->size}, c)) { Line().s("[z-init] ").s(s.name).s(": the new chart is not usable: missing state: ").s(st).end(); return false; }
        for (size_t i = 0; i < 47 && scxml::api().name(c)[i]; ++i) name[k][i] = scxml::api().name(c)[i];
    }
    if (!eq(name[0], name[1])) { Line().s("[z-init] ").s(s.name).s(": the new chart has another name").end(); return false; }
    g_pending.id = id;
    g_pending.size = size;
    restart(id);
    if (g_pending.id == id) { g_pending.id = -1; return false; } // 它現在沒有在用：沒有重建
    if (phys) *phys = live_phys(id);
    if (!g_quiet) Line().s("[z-init] ").s(s.name).s(": new statechart, ").d(size).s(" bytes").end();
    return true;
}

static bool debug_give(int id, Space& sp) {
    const uint8_t need = g_services[id].need;
    if (!(need & kNeedDebugd)) return true;
    uint32_t next = kDebugCopy + svc::kWindows; // 前面留給窗口（debug_page）
    auto copy = [&](uint32_t frame, uint64_t va, uint8_t rights) { return next < kDebugCopy + kDebugCopies && map_copy(sp, next++, frame, va, rights); };
    static svc::DebugDir dir;
    dir = svc::DebugDir{};
    dir.magic = svc::kDirMagic;
    dir.count = uint32_t(g_count);
    for (int i = 0; i < g_count; ++i) {
        if (!copy(kOutside + uint32_t(i) * 4, svc::kAllStatusVa + uint64_t(i) * kPage, R)) return false;
        if (need & kNeedDebug && !copy(kOutside + uint32_t(i) * 4 + 1, svc::kAllDebugVa + uint64_t(i) * kPage, R | W)) return false;
        for (uint32_t k = 0; k < svc::kFlightPages; ++k)
            if (!copy(kFlight + uint32_t(i) * svc::kFlightPages + k, svc::kAllFlightVa + uint64_t(i) * svc::kFlightPages * kPage + k * kPage, R)) return false;
        const Service& s = g_services[i];
        auto& e = dir.e[i];
        for (int k = 0; k < 32; ++k) e.name[k] = s.name[k];
        if (uint64_t at, size; s.elf && main_chart({file_data(s.elf), s.elf->size}, &at, &size)) { e.text[0] = s.elf->phys + at; e.size[0] = uint32_t(size); }
        if (table().live[i]) { e.text[1] = live_phys(i); e.size[1] = table().live[i]; }
        else if (s.chart) { e.text[1] = s.chart->phys; e.size[1] = uint32_t(s.chart->size); }
    }
    if (need & kNeedDebug)
        for (uint32_t k = 0; k < svc::kStagePages; ++k) if (!copy(kStage + k, svc::kStageVa + k * kPage, R | W)) return false;
    if (need & kNeedKlog)
        for (uint32_t k = 0; k < abi::kKlogPages; ++k)
            if (!copy(abi::kSlotKlog + k, svc::kKlogVa + k * kPage, k ? R : R | W)) return false;
    if (need & kNeedTrace && g_info->trace) {
        if (!copy(abi::kSlotTrace, svc::kTraceVa, R | W)) return false;
        dir.trace = 1;
    }
    if (need & kNeedConsole && need & kNeedKlog && g_info->console_kind) {
        const uint32_t cn = base(id) + kCNode;
        dir.console_kind = g_info->console_kind;
        dir.console_base = g_info->console_base;
        if (g_info->console_kind == 1) { if (call(cn, Method::Copy, svc::kSlotConsole, kSelf, abi::kSlotConsole) != Status::Ok) return g_why = "cannot give the serial port away", false; }
        else {
            dir.console_base &= kPage - 1;
            if (!copy(abi::kSlotConsole, svc::kConsoleVa, R | W)) return false;
        }
        if (call(cn, Method::Copy, svc::kSlotConsoleIrq, kSelf, kIrq) == Status::Ok) { // 沒有中斷線也沒關係：它每 50 ms 會看一次
            dir.console_irq = 1;
            call(kIrq, Method::IrqBind, base(id) + kServiceNote, svc::kBitConsole);
        }
    }
    return new_page(sp, svc::kDebugDirVa, R, reinterpret_cast<const uint8_t*>(&dir), sizeof dir);
}

// 停下來、把它的東西全部收回。做到一半重做一次也沒關係
void service_teardown(int id) {
    const uint32_t b = base(id);
    call(b + kThread, Method::Suspend);
    debug_take_back(id);
    devices_take_back(id);
    calls_take_back(id);
    driver_take_back(id); // 先停裝置，才收回記憶體
    call(kSelf, Method::Delete, kReply + uint32_t(id));
    for (uint32_t i = kOutsideCopy; i < kServiceNote; ++i) call(kSelf, Method::Delete, b + i); // 不是從它的記憶體切的：一格一格刪
    for (uint32_t i = kSceneCopy; i < kOwn; ++i) call(kSelf, Method::Delete, b + i);
    for (uint32_t i = kRegionCopy; i < kSlotsPer; ++i) call(kSelf, Method::Delete, b + i);
    call(kSelf, Method::Revoke, b + kUt);
    memset(where_of(id), 0, kSlotsPer * sizeof(uint32_t));
    // 記憶體收回來了，它不會再送也不會再讀：和 z-init 之間的兩條通道清空，才能告訴別人它不在了（publish）。
    // 留著的話，會被當成下一代送的，或讓下一代收到上一代的命令
    svc::skip_all(from_service(id));
    svc::skip_all(to_service(id));
    if (!(g_services[id].need & kNeedScreen)) return;
    for (uint32_t i = 0; i < kScreenCopies; ++i) call(kSelf, Method::Delete, kScreenCopy + i);
    static char gone[48]; // z-screen 正在走的話只先排隊，字串要留著
    size_t n = 0;
    for (const char* p = "peer.down."; *p; ++p) gone[n++] = *p;
    for (const char* p = g_services[id].name; *p; ++p) gone[n++] = *p;
    gone[n] = 0;
    screen_event(gone); // 它的記憶體收回來了，不會再畫：z-screen 這時才能自己畫
}

namespace {
bool usable(int id) { // 啟動以前就看得出來的問題
    const Service& s = g_services[id];
    if (!s.elf) { g_why = "no ELF file"; return false; }
    uint64_t size = 0;
    auto* i = static_cast<const svc::ServiceInfo*>(elf_section({file_data(s.elf), s.elf->size}, ".zeton.service", &size));
    if (!i || size < sizeof *i || i->magic != svc::kInfoMagic) { g_why = "no service description"; return false; }
    if (i->name[31] || !eq(i->name, s.name)) { g_why = "the file is for another service"; return false; }
    if (i->abi != svc::kAbiVersion || i->ring != svc::kRingVersion) { g_why = "built for another system call interface"; return false; }
    if (i->interpreter != scxml::api().version) { g_why = "built for another version of the shared interpreter"; return false; }
    return true;
}

bool build(int id, uint32_t generation, bool invoked) {
    const Service& s = g_services[id];
    const uint32_t b = base(id);
    Space sp{b + kSpace, b + kUt, b + kOwn, b + kRegionCopy, where_of(id), b};
    if (!make(sp, Type::Thread, 0, b + kThread) || !make(sp, Type::AddressSpace, 0, b + kSpace) || !make(sp, Type::CNode, svc::kSlotBits, b + kCNode)) return false;
    // 它的權能表：只有這四樣，加上叫醒往來對象的
    auto give = [&](uint32_t dst, uint32_t src, uint8_t rights, uint32_t badge) {
        return call(b + kCNode, Method::Mint, dst, kSelf, src, rights, badge) == Status::Ok || (g_why = "cannot fill the service's capability table", false);
    };
    if (!give(svc::kSlotInit, kEp, W, badge_of(id, generation)) || !give(svc::kSlotNote, b + kServiceNote, R, 0) || !give(svc::kSlotInitNote, kNote, W, sig_service(id)) ||
        !give(svc::kSlotThread, b + kThread, W, 0)) return false;
    svc::Boot boot{};
    for (int p; (p = partner(id, boot.peer_count)) >= 0; ++boot.peer_count) {
        const uint32_t k = boot.peer_count;
        auto& to = boot.peer[k];
        for (int i = 0; i < 32; ++i) to.name[i] = g_services[p].name[i];
        to.id = svc::number_of_index(uint32_t(p));
        const int in = channel(p, id), out = channel(id, p); // 兩邊都要能寫：讀的人要更新自己的索引
        to.in = in >= 0;
        to.out = out >= 0;
        const int ends = s.terminal == p ? id : g_services[p].terminal == id ? p : -1; // 送字的是哪一支
        to.term = ends == id ? 1 : ends == p ? 2 : 0;
        if (ends >= 0 && !map_copy(sp, b + kTermCopy + k, kTerm + uint32_t(ends), svc::kTermVa + k * kPage, R | W)) return false;
        const uint64_t va = svc::kPeerVa + k * 2 * kPage;
        if (in >= 0 && !map_copy(sp, b + kPeerCopy + k * 2, kChannel + uint32_t(in), va, R | W)) return false;
        if (out >= 0 && (!map_copy(sp, b + kPeerCopy + k * 2 + 1, kChannel + uint32_t(out), va + kPage, R | W) || !give(svc::kSlotPeerNote + k, base(p) + kServiceNote, W, 2))) return false;
    }
    uint64_t entry_pc = 0;
    if (!load_elf(sp, {file_data(s.elf), s.elf->size}, &entry_pc, svc::kImageMin, svc::kStackTop - 0x200000, 160)) return false;
    for (uint64_t i = 1; i <= svc::kStackPages; ++i)
        if (!new_page(sp, svc::kStackTop - i * kPage, R | W, nullptr, 0)) return false;
    boot.magic = svc::kBootMagic;
    boot.abi = svc::kAbiVersion;
    boot.id = svc::number_of_index(uint32_t(id));
    boot.generation = generation;
    boot.invoked = invoked;
    boot.manage = s.user != kNobody;
    if (s.user && !map_copy(sp, b + kManageCopy, kManage + uint32_t(id), svc::kManageVa, R | W)) return false;
    boot.clock_hz = g_info->clock_hz;
    for (int i = 0; i < 32; ++i) boot.name[i] = s.name[i];
    if (!live_install(id)) return false;
    if (table().builtin >> id & 1 && table().fix_target == uint32_t(id)) table().fix_generation = generation;
    if (const uint32_t live = table().builtin >> id & 1 ? 0 : table().live[id]) {
        boot.chart_size = live;
        static_assert(svc::kStagePages <= kPeerCopy - kChartCopy);
        for (uint32_t i = 0; i < svc::kStagePages; ++i)
            if (!map_copy(sp, b + kChartCopy + i, live_slot(id) + 1 + i, svc::kChartVa + i * kPage, R)) return false;
    } else if (s.chart && !(table().builtin >> id & 1) && s.chart->size <= svc::kChartMax && s.chart->pages <= kPeerCopy - kChartCopy) {
        boot.chart_size = s.chart->size;
        for (uint32_t i = 0; i < s.chart->pages; ++i)
            if (!map_copy(sp, b + kChartCopy + i, s.chart->slot + i, svc::kChartVa + i * kPage, R)) return false;
    }
    if (!calls_give(id, sp, boot)) return false;
    if (!new_page(sp, svc::kBootVa, R, reinterpret_cast<const uint8_t*>(&boot), sizeof boot)) return false;
    constexpr uint8_t rights[4] = {R | W, R, R | W, R | W}; // 狀態、除錯、進、出（通道兩邊都要寫自己的那個索引）
    for (uint32_t i = 0; i < 4; ++i)
        if (!map_copy(sp, b + kOutsideCopy + i, kOutside + uint32_t(id) * 4 + i, svc::kStatusVa + i * kPage, rights[i])) return false;
    for (uint32_t i = 0; i < svc::kFlightPages; ++i)
        if (!map_copy(sp, b + kFlightCopy + i, kFlight + uint32_t(id) * svc::kFlightPages + i, svc::kFlightVa + i * kPage, R | W)) return false;
    if (!debug_give(id, sp) || !board_give(id, sp) || !devices_give(id, sp) || !driver_give(id, sp)) return false;
    for (uint32_t i = 0; s.need & kNeedScene && i < kScenePages; ++i) if (!map_copy(sp, b + kSceneCopy + i, kScenePage + i, svc::kSceneVa + i * kPage, R)) return false;
    if (!map_lib(sp, b + kLibCopy)) return false;
    uint64_t top = svc::kStackTop;
#if defined(__x86_64__)
    top -= 16;
#endif
    const uint32_t t = b + kThread;
    // 故障訊息上的 badge：收到的人才知道是誰、第幾代
    if (call(kSelf, Method::Mint, b + kFaultEp, 0, kEp, W, badge_of(id, generation)) != Status::Ok || call(t, Method::Configure, b + kCNode, b + kSpace, b + kFaultEp) != Status::Ok) { g_why = "cannot configure the thread"; return false; }
    return call(t, Method::SetPriority, s.priority) == Status::Ok && call(t, Method::SetRegs, entry_pc, top, 0) == Status::Ok && call(t, Method::Resume) == Status::Ok;
}

int child_of(int parent, uint64_t handle) {
    for (int i = 0; i < g_count; ++i)
        if (entry(i).owner == parent + 1 && entry(i).handle == handle && entry(i).state != State::Off) return i;
    return -1;
}
// 故障的 pc 在哪個 state 的程式裡
void locate(int id, uint64_t pc, char (&out)[80]) {
    size_t n = 0;
    auto add = [&](const char* s, size_t max) { for (size_t i = 0; s[i] && i < max && n < sizeof out - 1; ++i) out[n++] = s[i]; };
    if (pc >= scxml::kSharedBase && pc < scxml::kSharedBase + scxml::kSharedSize) add("the shared interpreter", 40);
    else if (const FileInfo* f = g_services[id].statemap) {
        const uint8_t* p = file_data(f);
        auto* h = reinterpret_cast<const StatemapHeader*>(p);
        if (f->size >= sizeof *h && h->magic == kStatemapMagic && h->entry_size >= sizeof(StatemapEntry) && h->entry_size < 4096 && h->count <= (f->size - sizeof *h) / h->entry_size)
            for (uint32_t i = 0; i < h->count && !n; ++i) {
                auto* e = reinterpret_cast<const StatemapEntry*>(p + sizeof *h + uint64_t(i) * h->entry_size);
                if (e->kind != StatemapKind::Text || pc < e->start || pc >= e->end) continue;
                add(e->module, 32);
                add(".", 1);
                add(e->state, 48);
            }
    }
    if (!n) add("code shared by several states", 40);
    out[n] = 0;
}

void on_fault(int id, const Msg& m) {
    LastFault& f = g_last;
    f = LastFault{};
    f.id = id;
    f.kind = m.mr[0];
    f.pc = m.mr[1];
    f.addr = m.mr[2];
    f.access = m.mr[3];
    copy_status(id, f.state, f.event);
    locate(id, f.pc, f.where);
    f.stop = abi::FaultKind(f.kind) == abi::FaultKind::Break;
    Msg s; // 先不回：也許有人要看，看完才繼續或重啟
    s.mr[0] = kReply + uint32_t(id);
    f.kept = ipc(Op::SaveReply, 0, s) == Status::Ok;
    life_event(id, "fault");
}

// ---- z-debugd 的要求（zeton/service_abi.h 的 DebugOp）----
#ifdef ZETON_RELEASE
constexpr bool kMayPatch = false; // 出貨版沒有中斷點：不留可寫又可執行的別名
#else
constexpr bool kMayPatch = true;
#endif
bool debug_page(int dbg, int id, uint64_t va, uint32_t window, bool write) {
    if (window >= svc::kWindows || (write && !kMayPatch)) return false;
    call(kSelf, Method::Delete, kDebugCopy + window);
    const uint32_t* w = where_of(id);
    for (uint32_t i = 0; i < kSlotsPer; ++i) {
        if (!w[i] || w[i] - 1 != va / kPage) continue;
        if (write && i >= kLibCopy && i < kLibCopy + kLibPages) return false; // 大家共用的直譯器：改一個字全部都變
        Space sp{base(dbg) + kSpace, base(dbg) + kUt, 0, 0};
        return map_copy(sp, kDebugCopy + window, base(id) + i, svc::kWindowVa + window * kPage, write ? R | W : R);
    }
    return false;
}
// 服務送來的東西沒說是哪一支（0），或沒有這支：不做。每支服務一秒最多記一次
void nobody(int from, const char* what) {
    static uint64_t last[kMaxServices];
    if (last[from] && now() - last[from] < g_info->clock_hz) return;
    last[from] = now();
    if (!g_quiet) Line().s("[z-init] ").s(g_services[from].name).s(": ").s(what).s(" does not name a service, ignored").end();
}
bool debug_op(int dbg, svc::DebugOp op, int id, Msg& m) {
    if (id == dbg) return false;
    switch (op) {
    case svc::DebugOp::Attach: {
        if (!life_in(id, "running") && !life_in(id, "held") && !life_in(id, "inspecting")) return false;
        const uint32_t cn = base(dbg) + kCNode, slot = svc::kSlotTarget + uint32_t(id);
        call(cn, Method::Delete, slot);
        return call(cn, Method::Copy, slot, kSelf, base(id) + kThread) == Status::Ok;
    }
    case svc::DebugOp::Page: return debug_page(dbg, id, m.mr[1], uint32_t(m.mr[2]), m.mr[3]);
    case svc::DebugOp::Sync: return m.mr[1] < svc::kWindows && call(kDebugCopy + uint32_t(m.mr[1]), Method::SyncCode) == Status::Ok;
    case svc::DebugOp::Text: {
        const Service& s = g_services[id];
        uint64_t at = 0, size = 0;
        if (!s.elf || !main_chart({file_data(s.elf), s.elf->size}, &at, &size)) return false;
        m.mr[0] = s.elf->phys + at;
        m.mr[1] = size;
        return true;
    }
    case svc::DebugOp::Event: {
        char name[48];
        for (int i = 0; i < 48; ++i) name[i] = char(m.mr[1 + i / 8] >> (8 * (i % 8)));
        name[47] = 0;
        return !svc::reserved(name) && (life_in(id, "running") || life_in(id, "held")) && send_event(id, name);
    }
    case svc::DebugOp::Reload: {
        uint64_t phys = 0;
        if (!kMayPatch || m.mr[1] > svc::kStagePages * kPage || !reload_chart(id, reinterpret_cast<const char*>(kStageVa), uint32_t(m.mr[1]), &phys)) return false;
        m.mr[0] = phys;
        return true;
    }
    }
    return false;
}
void on_debug(int id, Msg& m) {
    const int who = svc::index_of_number(m.mr[0] >> 8 & 0xFF, uint32_t(g_count));
    const bool ok = g_services[id].need & kNeedDebug && who >= 0 && debug_op(id, svc::DebugOp(m.mr[0] & 0xFF), who, m);
    if (who < 0) nobody(id, "a debug call");
    Msg r;
    r.tag = uint64_t(!ok) << 32 | 2;
    r.mr[0] = m.mr[0];
    r.mr[1] = m.mr[1];
    ipc(Op::Reply, 0, r);
}

void on_ready(int id, const Msg& m) {
    Msg r;
    if (m.mr[0] != svc::kAbiVersion || m.mr[1] != svc::kRingVersion || m.mr[2] != scxml::api().version) {
        Line().s("[z-init] ").s(g_services[id].name).s(": refused, version mismatch").end();
        r.tag = uint64_t(1) << 32;
        ipc(Op::Reply, 0, r);
        life_refuse(id);
        return;
    }
    life_event(id, "ready");
    ipc(Op::Reply, 0, r);
}

// 結果類的名稱（done、error、peer）不替人轉送。每支服務一秒最多記一次
bool refuse(int id, const char* ev) {
    if (!svc::reserved(ev)) return false;
    static uint64_t last[kMaxServices];
    if (last[id] && now() - last[id] < g_info->clock_hz) return true;
    last[id] = now();
    if (!g_quiet) Line().s("[z-init] dropped reserved event ").s(ev).s(" from ").s(g_services[id].name).end();
    return true;
}

// 是這幾種 event 之一：它說的是哪一支服務。-1 = 不是，或沒說、沒有這支（記一行日誌，不做）
template <class... M> int says(int from, const svc::EventRing::Entry& e) {
    int who = -1;
    ([&] { if (eq(e.name, M::kName) && (who = svc::index_of_number(svc::unpack<M>(e.body).service, uint32_t(g_count))) < 0) nobody(from, e.name); }(), ...);
    return who;
}

void pump(int id) { // 服務送來的事件、請求
    svc::EventRing::Entry e;
    for (int n = 0; n < 64; ++n) {
        switch (svc::pop(from_service(id), e)) {
        case svc::Pop::Empty: return;
        case svc::Pop::Broken:
            g_last = LastFault{};
            g_last.id = id;
            g_last.channel = true;
            return life_event(id, "fault");
        case svc::Pop::Ok: break;
        }
        const int owner = entry(id).owner;
        const uint64_t number = svc::number_of(e); // Event 類以外的
        switch (e.op) {
        case svc::RingOp::ToParent:
            if (owner && !refuse(id, e.name)) push_to(owner - 1, svc::RingOp::Event, svc::body_of(e), e.name);
            break;
        case svc::RingOp::ToChild:
            if (int c = child_of(id, e.child); c >= 0 && !refuse(id, e.name)) push_to(c, svc::RingOp::Event, svc::body_of(e), e.name);
            break;
        case svc::RingOp::Invoke: {
            const int c = find_service(e.name);
            const char* why = nullptr;
            if (number >= 8 || c < 0 || !(g_services[id].may_invoke >> c & 1)) why = "not allowed by services.xml";
            else if (!life_in(c, "off")) why = life_in(c, "gave_up") ? "given up" : "already running";
            else { life_start(c, id + 1, int(number)); break; } // 起不來的話，它的圖會通知叫它的人
            if (!g_quiet) Line().s("[z-init] ").s(g_services[id].name).s(" invokes ").s(e.name).s(": ").s(why).end();
            push_to(id, svc::RingOp::InvokeError, svc::number(number), nullptr);
            break;
        }
        case svc::RingOp::Cancel:
            if (int c = child_of(id, number); c >= 0) life_stop(c, false);
            break;
        case svc::RingOp::Done:
            if (!owner) break; // 開機就啟動的：留著，看板上看得到它結束了
            life_stop(id, true);
            return;
        case svc::RingOp::ToInit: {
            static const char* const drawing[] = {"gfx.want", "gfx.back"}; // 只有拿到畫面的那支可以說
            for (const char* k : drawing) if (eq(e.name, k) && g_services[id].need & kNeedScreen) screen_event(k);
            const int fix = says<msg::agent::propose>(id, e);
            if (fix >= 0 && g_services[id].need & kNeedScene) fix_propose(id, fix);
            const int who = says<msg::target::hold, msg::target::resume, msg::target::done, msg::cmd::restart>(id, e);
            if (who >= 0 && who != id && g_services[id].need & kNeedDebug) life_command(who, e.name);
            break;
        }
        case svc::RingOp::Broken:
            ++g_broken;
            if (const int who = svc::index_of_number(number, uint32_t(g_count)); who >= 0 && !g_quiet) Line().s("[z-init] ").s(g_services[id].name).s(": the channel from ").s(g_services[who].name).s(" was corrupted, its events are lost").end();
            break;
        default: break;
        }
    }
    ring_bell(kNote); // 還有：下一輪再來，別人才輪得到（自己的訊號不帶服務編號，所以下面 step 會全部看一次）
}

} // namespace
void service_pump(int id) { pump(id); }
namespace {
void drain_console() {
    for (;;) {
        Msg m;
        raw(Op::DebugGetc, 0, m);
        if (int64_t(m.mr[0]) < 0) return;
        Line().s("[z-init] key ").d(m.mr[0]).end();
    }
}
} // namespace

int find_service(const char* name) {
    for (int i = 0; i < g_count; ++i) if (eq(g_services[i].name, name)) return i;
    return -1;
}
svc::Status& status_of(int id) { return outside<svc::Status>(id, 0); }
svc::Debug& debug_of(int id) { return outside<svc::Debug>(id, 1); }
svc::EventRing& to_service(int id) { return outside<svc::EventRing>(id, 2); }
svc::EventRing& from_service(int id) { return outside<svc::EventRing>(id, 3); }
void copy_status(int id, char (&state)[64], char (&event)[48]) {
    auto grab = [](char* d, const char* s, size_t n) {
        for (size_t i = 0; i < n; ++i) { char c = static_cast<const volatile char*>(s)[i]; d[i] = c >= ' ' && c < 127 ? c : 0; }
        d[n - 1] = 0;
    };
    grab(state, status_of(id).state, 64);
    grab(event, status_of(id).event, 48);
}
bool send_event(int id, const char* ev, const svc::Body& body) { return push_to(id, svc::RingOp::Event, body, ev); }

bool service_build(int id, bool* refused) {
    Entry& e = entry(id);
    heartbeat();
    service_teardown(id);
    for (int i = 0; i < 4; ++i) clear_page(&outside<uint8_t>(id, i));
    ++e.generation;
    seal(e);
    for (uint32_t k = 0; k < svc::kMaxPeers; ++k)
        if (const int p = partner(id, k); p >= 0) debug_of(id).peers[k] = presence(p); // 它一起來就知道誰在
    for (int p = 0, k = 0, c = 0; p < g_count; ++p) {
        if (g_services[id].may_call >> p & 1) debug_of(id).calls[k++] = presence(p);
        if (g_services[p].may_call >> id & 1) debug_of(id).clients[c++] = presence(p);
    }
    if (g_services[id].dma_index >= 0 && !driver_take_back(id)) return g_why = "its device does not stop, so its memory cannot be used again", false;
    *refused = !usable(id);
    if (*refused) return false;
    g_why = "cannot start the thread";
    if (build(id, e.generation, e.owner != 0)) return true;
    service_teardown(id);
    return false;
}

void write_scene(int id) {
    auto& e = scene().e[id];
    const LastFault& f = g_last;
    auto put = [](volatile char* d, size_t cap, const char* s) { size_t n = 0; for (; n + 1 < cap && s[n]; ++n) d[n] = s[n]; for (; n < cap; ++n) d[n] = 0; };
    char state[64], event[48];
    copy_status(id, state, event);
    const bool known = f.id == id && f.state[0]; // 卡住、通道壞了：沒有故障訊息，看狀態頁
    const char* now_in = known ? f.state : state;
    bool same = e.faults;
    for (size_t i = 0; same && i < 64; ++i) { if (e.state[i] != now_in[i]) same = false; if (!now_in[i]) break; }
    e.same_state = same ? e.same_state + 1 : 1;
    e.faults = e.faults + 1;
    e.generation = entry(id).generation;
    e.kind = f.id == id ? uint32_t(f.kind) : 0;
    e.chart_from = status_of(id).chart_from;
    e.pc = f.id == id ? f.pc : 0;
    e.addr = f.id == id ? f.addr : 0;
    put(e.name, sizeof e.name, g_services[id].name);
    put(e.state, sizeof e.state, now_in);
    put(e.event, sizeof e.event, known ? f.event : event);
    put(e.where, sizeof e.where, f.id == id ? f.where : "");
    svc::fence();
}

void report_fault(int id) {
    static const char* const kinds[] = {"?", "page fault", "illegal instruction", "breakpoint", "arithmetic fault", "FPU used", "fault"};
    static const char* const access[] = {"", " read ", " write ", " exec "};
    const LastFault& f = g_last;
    Line l;
    l.s("[z-init] ").s(g_services[id].name).s(" fault: ");
    if (f.channel) l.s("its event channel is corrupted");
    else if (f.stuck) l.s("it stopped responding");
    else if (f.lost) l.s("while no z-init was watching");
    else {
        l.s(kinds[f.kind < 7 ? f.kind : 0]).s(access[f.access & 3]);
        if (f.access & 3) l.h(f.addr);
        l.s("  in ").s(f.where).s("  (state ").s(f.state).s(", event ").s(f.event[0] ? f.event : "-").s(")  pc=").h(f.pc);
    }
    l.s("  #").d(entry(id).restarts + 1).end();
}

bool service_wake(int id) {
    Msg r, m;
    if (invoke(&r, base(id) + kThread, Method::GetRegs) != Status::Ok) return false;
    if (ThreadState(r.mr[2]) == ThreadState::Inactive) return call(base(id) + kThread, Method::Resume) == Status::Ok; // 是我們 Suspend 的
    m.tag = uint64_t(abi::kFaultResumeAt) << 32 | 1;
    m.mr[0] = r.mr[0];
    return ipc(Op::Reply, kReply + uint32_t(id), m) == Status::Ok;
}
bool tell_debugd(int id, const char* ev, const svc::Body& body) {
    const int dbg = service_needing(kNeedDebug);
    return dbg >= 0 && dbg != id && life_in(dbg, "running") && send_event(dbg, ev, body);
}

// ---- 只做一次的準備 ----
void services_init() {
    const Space shared{0, kSharedUt, 0, 0};
    bool ok = make(shared, Type::Endpoint, 0, kEp) && make(shared, Type::Endpoint, 0, kPeerEp) && make(shared, Type::Notification, 0, kNote) && make(shared, Type::Notification, 0, kPeerNote);
    Line().s("[z-init] ").d(uint64_t(g_count)).s(" services").end();
    const Space ram{0, biggest_ram(), 0, 0};
    for (int i = 0; ok && i < g_count; ++i) ok = make(ram, Type::Untyped, kServiceBits, base(i) + kUt);
    for (uint32_t i = 0; ok && i < uint32_t(g_count) * 4; ++i) ok = make(shared, Type::Frame, 12, kOutside + i);
    for (uint32_t i = 0; ok && i < uint32_t(g_count) * svc::kFlightPages; ++i) ok = make(shared, Type::Frame, 12, kFlight + i);
    for (int i = 0; ok && i < g_count; ++i) ok = make(shared, Type::Notification, 0, base(i) + kServiceNote);
    for (int i = 0; ok && i < g_count; ++i)
        for (int k = 0; ok && k < g_count; ++k)
            if (const int c = channel(i, k); c >= 0) ok = make(shared, Type::Frame, 12, kChannel + uint32_t(c));
    for (int i = 0; ok && i < g_count; ++i)
        ok = (!g_services[i].user || make(shared, Type::Frame, 12, kManage + uint32_t(i))) && (g_services[i].terminal < 0 || make(shared, Type::Frame, 12, kTerm + uint32_t(i)));
    ok = ok && calls_init() && drivers_init();
    if (!ok) Line().s("[z-init] cannot prepare for services: ").s(g_why).end();
}

void console_init() {
    if (!g_info->console_irq || call(abi::kSlotIrqControl, Method::IrqGet, g_info->console_irq, kIrq) != Status::Ok) return;
    call(kIrq, Method::IrqBind, kNote, kSigConsole);
    take_console();
}
void take_console() {
    drain_console();
    call(kIrq, Method::IrqAck);
    drain_console(); // 遮著的時候才到的字，上緣觸發的線不會再通知一次
}

// ---- 主迴圈 ----
void heartbeat() { table().beat[g_me] = table().beat[g_me] + 1; }
void set_tick(uint64_t us) {
    g_period = us * (g_info->clock_hz / 1000000);
    call(kInstance[g_me].thread, Method::SetTimer, now() + g_period, kSigTick);
}

// 收日誌的開機：開機 20 秒後重開。驗收還沒做完就再等，最多 2 分鐘——做到一半的日誌看不出什麼
static void check_reboot() {
    const uint64_t at = table().reboot_at;
    if (!at || now() < at || (table().phase < 100 && now() < at + 100 * g_info->clock_hz)) return;
    table().reboot_at = 0; // 只試一次
    role("reboot.due");
}
void step() {
    Msg m;
    uint32_t badge = 0;
    if (ipc(Op::Recv, kEp, m, &badge) != Status::Ok) return;
    const uint32_t label = uint32_t(m.tag >> 32);
    if (label == abi::kLabelSignal) {
        const uint64_t bits = m.mr[0];
        if (bits & kSigTick) {
            heartbeat();
            call(kInstance[g_me].thread, Method::SetTimer, now() + g_period, kSigTick);
            static uint64_t last = 0;
            if (now() - last >= 100 * ms()) { last = now(); check_peer(); life_tick(); board_draw(); check_reboot(); }
        }
        if (bits & kSigConsole) take_console();
        for (int id = 0; id < g_count; ++id)
            if ((bits & sig_service(id)) || (bits & kSigTick)) pump(id);
        return;
    }
    const int id = int(badge & 0xFF);
    if (!(badge & kBadgeService) || id >= g_count || badge != badge_of(id, entry(id).generation)) { // 已經被換掉的那一代
        Msg r;
        r.tag = uint64_t(1) << 32;
        ipc(Op::Reply, 0, r);
        return;
    }
    if (label == abi::kLabelFault) on_fault(id, m);
    else if (label == svc::kCallReady) on_ready(id, m);
    else if (label == svc::kCallDebug) on_debug(id, m);
    else if (label == svc::kCallManage) on_manage(id, m);
    else if (label == svc::kCallDevice) on_device(id, m);
    else { Msg r; r.tag = uint64_t(1) << 32; ipc(Op::Reply, 0, r); }
}

} // namespace zeton::zi
