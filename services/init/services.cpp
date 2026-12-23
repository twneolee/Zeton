// Zeton z-init — 啟動、停止、故障、重啟、<invoke>，和主的主迴圈
#include "init.h"

namespace zeton::zi {

bool g_quiet = false;
LastFault g_last;

namespace {
uint64_t g_period = 0; // 計時器，單位是時鐘

Entry& entry(int id) { return table().e[id]; }
template <class T> T& outside(int id, int page) { return *reinterpret_cast<T*>(kOutsideVa + uint64_t(id) * 0x10000 + uint64_t(page) * kPage); }
svc::EventRing& to_service(int id) { return outside<svc::EventRing>(id, 2); }
svc::EventRing& from_service(int id) { return outside<svc::EventRing>(id, 3); }

void clear_page(void* p) { memset(p, 0, kPage); }
void ring_bell(uint32_t slot) { Msg m; m.mr[0] = 1; ipc(Op::Send, slot, m); }

bool push_to(int id, svc::RingOp op, uint64_t data, const char* name) {
    if (!svc::push(to_service(id), op, data, name)) return false;
    ring_bell(base(id) + kServiceNote);
    return true;
}
void tell_owner(int owner, svc::RingOp op, int handle) {
    if (owner) push_to(owner - 1, op, uint64_t(handle), nullptr);
}

// 停下來、把它的東西全部收回。做到一半重做一次也沒關係
void teardown(int id) {
    const uint32_t b = base(id);
    call(b + kThread, Method::Suspend);
    call(kSelf, Method::Delete, kReply + uint32_t(id));
    for (uint32_t i = kOutsideCopy; i < kServiceNote; ++i) call(kSelf, Method::Delete, b + i); // 不是從它的記憶體切的：一格一格刪
    call(kSelf, Method::Revoke, b + kUt);
}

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
    Space sp{b + kSpace, b + kUt, b + kOwn, b + kSlotsPer};
    if (!make(sp, Type::Thread, 0, b + kThread) || !make(sp, Type::AddressSpace, 0, b + kSpace) || !make(sp, Type::CNode, 6, b + kCNode) || !make(sp, Type::Notification, 0, b + kServiceNote)) return false;
    // 它的權能表：只有這四樣
    auto give = [&](uint32_t dst, uint32_t src, uint8_t rights, uint32_t badge) {
        return call(b + kCNode, Method::Mint, dst, kSelf, src, rights, badge) == Status::Ok || (g_why = "cannot fill the service's capability table", false);
    };
    if (!give(svc::kSlotInit, kEp, W, badge_of(id, generation)) || !give(svc::kSlotNote, b + kServiceNote, R, 0) || !give(svc::kSlotInitNote, kNote, W, sig_service(id)) ||
        !give(svc::kSlotThread, b + kThread, W, 0)) return false;
    uint64_t entry_pc = 0;
    if (!load_elf(sp, {file_data(s.elf), s.elf->size}, &entry_pc, svc::kImageMin, svc::kStackTop - 0x200000, 80)) return false;
    for (uint64_t i = 1; i <= svc::kStackPages; ++i)
        if (!new_page(sp, svc::kStackTop - i * kPage, R | W, nullptr, 0)) return false;
    svc::Boot boot{};
    boot.magic = svc::kBootMagic;
    boot.abi = svc::kAbiVersion;
    boot.id = uint32_t(id);
    boot.generation = generation;
    boot.invoked = invoked;
    boot.clock_hz = g_info->clock_hz;
    for (int i = 0; i < 32; ++i) boot.name[i] = s.name[i];
    if (s.chart && s.chart->size <= svc::kChartMax && s.chart->pages <= kFaultEp - kChartCopy) {
        boot.chart_size = s.chart->size;
        for (uint32_t i = 0; i < s.chart->pages; ++i)
            if (!map_copy(sp, b + kChartCopy + i, s.chart->slot + i, svc::kChartVa + i * kPage, R)) return false;
    }
    if (!new_page(sp, svc::kBootVa, R, reinterpret_cast<const uint8_t*>(&boot), sizeof boot)) return false;
    constexpr uint8_t rights[4] = {R | W, R, R | W, R | W}; // 狀態、除錯、進、出（通道兩邊都要寫自己的那個索引）
    for (uint32_t i = 0; i < 4; ++i)
        if (!map_copy(sp, b + kOutsideCopy + i, kOutside + uint32_t(id) * 4 + i, svc::kStatusVa + i * kPage, rights[i])) return false;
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
void stop_children(int id) {
    for (int i = 0; i < g_count; ++i)
        if (entry(i).owner == id + 1) stop_service(i, State::Off);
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

// 又壞了一次：重啟，或放棄。30 秒內第 4 次就放棄
void punish(int id) {
    Entry& e = entry(id);
    const uint64_t t = now();
    if (!e.faults || t - e.window > 30 * g_info->clock_hz) { e.window = t; e.faults = 0; }
    ++e.faults;
    const int owner = e.owner, handle = e.handle;
    const bool give_up = e.faults > 3;
    if (!give_up) ++e.restarts;
    seal(e);
    if (!give_up && start_service(id, owner, handle)) return;
    if (give_up) Line().s("[z-init] ").s(g_services[id].name).s(": faulted 4 times in 30 s, giving up").end();
    stop_service(id, State::Abandoned);
    tell_owner(owner, svc::RingOp::InvokeError, handle);
}

void on_fault(int id, const Msg& m) {
    LastFault& f = g_last;
    f.id = id;
    f.kind = m.mr[0];
    f.pc = m.mr[1];
    f.addr = m.mr[2];
    f.access = m.mr[3];
    copy_status(id, f.state, f.event);
    locate(id, f.pc, f.where);
    if (abi::FaultKind(f.kind) == abi::FaultKind::Break && debug_of(id).enabled && status_of(id).stopped != svc::Stop::None) { // 停點：留著不回，直到有人說繼續
        Msg s;
        s.mr[0] = kReply + uint32_t(id);
        if (ipc(Op::SaveReply, 0, s) == Status::Ok) { entry(id).state = State::Held; seal(entry(id)); return; }
    }
    if (!g_quiet) {
        static const char* const kinds[] = {"?", "page fault", "illegal instruction", "breakpoint", "arithmetic fault", "FPU used", "fault"};
        static const char* const access[] = {"", " read ", " write ", " exec "};
        Line l;
        l.s("[z-init] ").s(g_services[id].name).s(" fault: ").s(kinds[f.kind < 7 ? f.kind : 0]).s(access[f.access & 3]);
        if (f.access & 3) l.h(f.addr);
        l.s("  in ").s(f.where).s("  (state ").s(f.state).s(", event ").s(f.event[0] ? f.event : "-").s(")  pc=").h(f.pc).s("  #").d(entry(id).restarts + 1).end();
    }
    punish(id);
}

void on_ready(int id, const Msg& m) {
    Msg r;
    if (m.mr[0] != svc::kAbiVersion || m.mr[1] != svc::kRingVersion || m.mr[2] != scxml::api().version) {
        Line().s("[z-init] ").s(g_services[id].name).s(": refused, version mismatch").end();
        r.tag = uint64_t(1) << 32;
        ipc(Op::Reply, 0, r);
        const int owner = entry(id).owner, handle = entry(id).handle;
        stop_service(id, State::Refused);
        tell_owner(owner, svc::RingOp::InvokeError, handle);
        return;
    }
    if (entry(id).state == State::Starting) { entry(id).state = State::Running; seal(entry(id)); }
    ipc(Op::Reply, 0, r);
}

void pump(int id) { // 服務送來的事件、請求
    svc::EventRing::Entry e;
    for (int n = 0; n < 64; ++n) {
        switch (svc::pop(from_service(id), e)) {
        case svc::Pop::Empty: return;
        case svc::Pop::Broken:
            Line().s("[z-init] ").s(g_services[id].name).s(": its event channel is corrupted").end();
            return punish(id);
        case svc::Pop::Ok: break;
        }
        const int owner = entry(id).owner, handle = entry(id).handle;
        switch (e.op) {
        case svc::RingOp::ToParent:
            if (owner) push_to(owner - 1, svc::RingOp::Event, 0, e.name);
            break;
        case svc::RingOp::ToChild:
            if (int c = child_of(id, e.data); c >= 0) push_to(c, svc::RingOp::Event, 0, e.name);
            break;
        case svc::RingOp::Invoke: {
            const int c = find_service(e.name);
            const char* why = nullptr;
            if (e.data >= 8 || c < 0 || !(g_services[id].may_invoke >> c & 1)) why = "not allowed by services.xml";
            else if (entry(c).state != State::Off && entry(c).state != State::Refused) why = entry(c).state == State::Abandoned ? "given up" : "already running";
            else if (!start_service(c, id + 1, int(e.data))) why = "cannot start";
            if (!why) break;
            if (!g_quiet) Line().s("[z-init] ").s(g_services[id].name).s(" invokes ").s(e.name).s(": ").s(why).end();
            push_to(id, svc::RingOp::InvokeError, e.data, nullptr);
            break;
        }
        case svc::RingOp::Cancel:
            if (int c = child_of(id, e.data); c >= 0) stop_service(c, State::Off);
            break;
        case svc::RingOp::Done:
            if (!owner) break; // 開機就啟動的：留著，看板上看得到它結束了
            stop_service(id, State::Off);
            tell_owner(owner, svc::RingOp::InvokeDone, handle);
            return;
        default: break;
        }
    }
    ring_bell(kNote); // 還有：下一輪再來，別人才輪得到（自己的訊號不帶服務編號，所以下面 step 會全部看一次）
}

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
void copy_status(int id, char (&state)[64], char (&event)[48]) {
    auto grab = [](char* d, const char* s, size_t n) {
        for (size_t i = 0; i < n; ++i) { char c = static_cast<const volatile char*>(s)[i]; d[i] = c >= ' ' && c < 127 ? c : 0; }
        d[n - 1] = 0;
    };
    grab(state, status_of(id).state, 64);
    grab(event, status_of(id).event, 48);
}
bool send_event(int id, const char* ev) { return push_to(id, svc::RingOp::Event, 0, ev); }

bool start_service(int id, int owner, int handle) {
    Entry& e = entry(id);
    heartbeat();
    stop_children(id);
    begin(id, Phase::Start);
    if (table().poison == uint32_t(id) + 1) *reinterpret_cast<volatile int*>(g_info->magic - abi::kInitInfoMagic) = 1; // 測試：這支服務會害死 z-init
    teardown(id);
    for (int i = 0; i < 4; ++i) clear_page(&outside<uint8_t>(id, i));
    e.owner = uint8_t(owner);
    e.handle = uint8_t(handle);
    ++e.generation;
    seal(e);
    if (!usable(id)) {
        Line().s("[z-init] ").s(g_services[id].name).s(": refused, ").s(g_why).end();
        teardown(id);
        e.owner = 0;
        finish(id, State::Refused);
        return false;
    }
    g_why = "cannot start the thread";
    if (!build(id, e.generation, owner != 0)) {
        Line().s("[z-init] ").s(g_services[id].name).s(": cannot start, ").s(g_why).end();
        teardown(id);
        e.owner = 0;
        finish(id, State::Off);
        return false;
    }
    finish(id, State::Starting);
    return true;
}

void stop_service(int id, State after) {
    stop_children(id);
    begin(id, Phase::Stop);
    teardown(id);
    entry(id).owner = 0;
    finish(id, after);
}

void restart(int id) {
    Entry& e = entry(id);
    e.faults = 0;
    e.tries = 0;
    seal(e);
    start_service(id, e.owner, e.handle);
}

bool resume(int id) {
    Msg r, m;
    if (entry(id).state != State::Held || invoke(&r, base(id) + kThread, Method::GetRegs) != Status::Ok) return false;
    // x86 的 int3 執行完才停；其他架構停在那條指令上，要跳過去
    m.tag = uint64_t(abi::kFaultResumeAt) << 32 | 1;
    m.mr[0] = r.mr[0] + (g_info->arch ? 4 : 0);
    if (ipc(Op::Reply, kReply + uint32_t(id), m) != Status::Ok) return false;
    entry(id).state = State::Running;
    seal(entry(id));
    return true;
}

// ---- 只做一次的準備 ----
void services_init() {
    const Space shared{0, kSharedUt, 0, 0};
    bool ok = make(shared, Type::Endpoint, 0, kEp) && make(shared, Type::Endpoint, 0, kPeerEp) && make(shared, Type::Notification, 0, kNote) && make(shared, Type::Notification, 0, kPeerNote);
    for (uint32_t i = 0; ok && i < uint32_t(g_count) * 4; ++i) ok = make(shared, Type::Frame, 12, kOutside + i);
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

// ---- 接手 ----
// 表的內容不直接相信。檢查碼不對，或停在「準備」的那一筆就是可疑的：害死前一隻的多半就是它。先停住、不碰，其他照常
void adopt_services() {
    uint32_t suspects = 0;
    for (int id = 0; id < g_count; ++id) {
        Entry& e = entry(id);
        const bool good = sound(e);
        if (good && e.phase == Phase::None) {
            if (e.owner && entry(e.owner - 1).state == State::Off) e.owner = 0, seal(e);
            continue;
        }
        ++suspects;
        call(base(id) + kThread, Method::Suspend);
        const uint8_t tries = good ? e.tries : 1;
        const uint32_t restarts = good ? e.restarts : 0, generation = good ? e.generation : uint32_t(now());
        const uint8_t owner = good ? e.owner : 0, handle = good ? e.handle : 0;
        e = Entry{};
        e.tries = tries;
        e.restarts = restarts;
        e.generation = generation;
        e.owner = owner;
        e.handle = handle;
        e.state = tries >= 2 ? State::Abandoned : State::Quarantined; // 只給一次機會：再害死一隻就不碰了
        seal(e);
        if (!g_quiet) Line().s("[z-init] ").s(g_services[id].name).s(good ? ": was being changed when z-init died, " : ": its table entry is damaged, ").s(tries >= 2 ? "giving up" : "quarantined").end();
    }
    table().quarantined = suspects;
}

// 有了新的備援才做
void rebuild_quarantined() {
    for (int id = 0; id < g_count; ++id) {
        Entry& e = entry(id);
        if (e.state == State::Quarantined) {
            if (g_services[id].on_invoke && !e.owner) stop_service(id, State::Off); // 沒有人在等它了
            else { ++e.restarts; seal(e); start_service(id, e.owner, e.handle); }
        } else if (e.state == State::Starting || e.state == State::Running) { // 故障的訊息跟著前一隻不見了
            Msg r;
            if (invoke(&r, base(id) + kThread, Method::GetRegs) != Status::Ok || ThreadState(r.mr[2]) == ThreadState::Faulted) punish(id);
        }
    }
    for (int id = 0; id < g_count; ++id) pump(id); // 前一隻還沒處理的
}

// ---- 主迴圈 ----
void heartbeat() { table().beat[g_me] = table().beat[g_me] + 1; }
void set_tick(uint64_t us) {
    g_period = us * (g_info->clock_hz / 1000000);
    call(kInstance[g_me].thread, Method::SetTimer, now() + g_period, kSigTick);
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
            if (now() - last >= 100 * ms()) { last = now(); check_peer(); board_draw(); }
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
    else { Msg r; r.tag = uint64_t(1) << 32; ipc(Op::Reply, 0, r); }
}

} // namespace zeton::zi
