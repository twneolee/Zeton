// class target：z-target.scxml，被除錯的一支服務。GDB、面板的停點、故障時抄現場都會停住同一支服務，所以都經過這裡
//
// 停著還是在跑以 z-init 說的為準（service.held、service.up）；這裡只在停著的時候碰它的暫存器和中斷點。
// 中斷點：gdb 要的記在 breaks，繼續跑之前才放進程式，停下來就拿掉，所以看到的程式都是原樣。
#include "debugd.h"

ZT_CHART("z-target.scxml")

static target g_targets[kMaxServices];
target& target::of(uint32_t i) { g_targets[i].id = i; return g_targets[i]; }
target* target::by_session(int s) {
    for (auto& t : g_targets) if (s > 0 && t.session == s) return &t;
    return nullptr;
}
bool target::open() {
    if (session < 0) session = zt::open("z-target.scxml", this, svc::number_of_index(id));
    return session >= 0;
}
void target::tick() {
    if (deadline && sys::now() > deadline) { deadline = 0; zt::post_to(session, "timeout"); }
    if (session >= 0 && zt::in(session, "free")) { zt::close(session); session = -1; } // 沒有人在看：位置讓出來
}

// ---- 記憶體：窗口留著上次那一頁，連續讀不用每次都要 ----
static struct { uint64_t page; uint32_t id; bool valid; } g_window[svc::kWindows];
void target::forget_pages() { for (auto& w : g_window) w.valid = false; }
uint8_t* target::page(uint64_t va, bool write) const {
    const uint32_t w = write ? 1 : 0;
    auto& g = g_window[w];
    if (!g.valid || g.page != va >> 12 || g.id != id) {
        g.valid = va < abi::kUserTop && ask(svc::DebugOp::Page, id, va, w, write);
        g.page = va >> 12;
        g.id = id;
        if (!g.valid) return nullptr;
    }
    return reinterpret_cast<uint8_t*>(svc::kWindowVa + w * 0x1000 + (va & 0xFFF));
}
bool target::read(uint64_t va, uint8_t* d, uint32_t n) const {
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* p = page(va + i, false);
        if (!p) return false;
        d[i] = *const_cast<const volatile uint8_t*>(p);
    }
    return true;
}
bool target::write(uint64_t va, const uint8_t* s, uint32_t n) const {
    for (uint32_t i = 0; i < n; ++i) if (!page(va + i, true)) return false; // 先確定全部寫得到
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t* p = page(va + i, true);
        if (!p) return false;
        *const_cast<volatile uint8_t*>(p) = s[i];
        if (i + 1 == n || ((va + i + 1) & 0xFFF) == 0) ask(svc::DebugOp::Sync, id, 1); // 可能是程式
    }
    return true;
}

// ---- 暫存器 ----
bool target::read_regs() {
    for (int g = 0; g < kGroups; ++g) {
        sys::Msg m;
        if (sys::invoke(&m, svc::kSlotTarget + id, abi::Method::ReadRegs, g) != abi::Status::Ok) return false;
        for (int i = 0; i < 6; ++i) reg[g * 6 + i] = m.mr[i];
    }
    changed = false;
    return true;
}
bool target::write_regs() {
    if (!changed) return true;
    for (int g = 0; g < kGroups; ++g) {
        const uint64_t* v = &reg[g * 6];
        if (sys::call(svc::kSlotTarget + id, abi::Method::WriteRegs, g, v[0], v[1], v[2], v[3], v[4], v[5]) != abi::Status::Ok) return false;
    }
    changed = false;
    return true;
}

// ---- 中斷點 ----
bool target::put(Patch& p) {
    if (p.in) return true;
    if (!read(p.va, p.was, kTrapLen) || !write(p.va, kTrap, kTrapLen)) return false;
    return p.in = true;
}
bool target::lift(Patch& p) {
    if (!p.in) return true;
    if (!write(p.va, p.was, kTrapLen)) return false;
    p.in = false;
    return true;
}
bool target::lift_all() {
    bool ok = lift(temp);
    for (auto& b : breaks) ok = lift(b) && ok;
    return ok;
}
bool target::ours(uint64_t va) const { // 放過中斷點的地方，拿掉的也算：可能是拿掉以前就停下來的
    for (const auto& b : breaks) if (b.va == va && va) return true;
    return temp.va == va && va;
}
bool target::trap_at(uint64_t va) {
    uint8_t now[kTrapLen];
    if (!read(va, now, kTrapLen)) return false;
    for (uint32_t i = 0; i < kTrapLen; ++i) if (now[i] != kTrap[i]) return false;
    return true;
}
bool target::add_break(uint64_t va) {
    if (va % kTrapLen || !va || !page(va, true)) return false;
    Patch* spare = nullptr;
    for (auto& b : breaks) {
        if (b.va == va) return b.wanted = true;
        if (!b.wanted && !b.in && !spare) spare = &b;
    }
    if (!spare) return false;
    *spare = Patch{};
    spare->va = va;
    return spare->wanted = true;
}
void target::del_break(uint64_t va) { for (auto& b : breaks) if (b.va == va) b.wanted = false; }

// 剛停下來：把 PC 整理成「下一條要執行的」，之後照這個 PC 繼續就對了
void target::fix_pc() {
    if (kind != abi::FaultKind::Break) return;
    uint64_t& pc = reg[kPc];
    if (status(id).stopped != svc::Stop::None) { // 停點：服務自己執行的斷點指令，跳過去
        if (!kTrapPassed) { pc += kTrapLen; changed = true; }
    } else if (kTrapPassed && !stepping && ours(pc - kTrapLen)) { // 我們放的中斷點：原來那條指令還沒執行，退回去
        pc -= kTrapLen;
        changed = true;
    }
}

#if defined(__riscv)
// 沒有硬體單步：算出這一條之後到哪裡，在那裡放暫時的中斷點。服務編譯時沒有壓縮指令
bool target::soft_step() {
    uint32_t in;
    const uint64_t pc = reg[kPc];
    if (!read(pc, reinterpret_cast<uint8_t*>(&in), 4)) return false;
    const uint32_t rd = in >> 7 & 31;
    const uint64_t a = in >> 15 & 31 ? reg[in >> 15 & 31] : 0, b = in >> 20 & 31 ? reg[in >> 20 & 31] : 0;
    uint64_t next = pc + 4;
    switch (in & 0x7F) {
    case 0x6F: next = pc + uint64_t(int64_t(int32_t((in & 0x80000000) | (in & 0xFF000) << 11 | (in >> 20 & 1) << 22 | (in >> 21 & 0x3FF) << 12)) >> 11); break;
    case 0x67: next = (a + uint64_t(int64_t(int32_t(in) >> 20))) & ~1ull; break;
    case 0x63: {
        bool take = false;
        switch (in >> 12 & 7) {
        case 0: take = a == b; break;
        case 1: take = a != b; break;
        case 4: take = int64_t(a) < int64_t(b); break;
        case 5: take = int64_t(a) >= int64_t(b); break;
        case 6: take = a < b; break;
        case 7: take = a >= b; break;
        }
        const int32_t off = int32_t((in & 0x80000000) | (in >> 7 & 1) << 30 | (in >> 25 & 0x3F) << 24 | (in >> 8 & 0xF) << 20) >> 19;
        if (take) next = pc + uint64_t(int64_t(off));
        break;
    }
    }
    if (next != pc + 4 && !page(next, true)) next = rd ? pc + 4 : reg[1]; // 進到大家共用的直譯器：那裡不能放，當成走過整個呼叫
    temp = Patch{};
    temp.va = next;
    return put(temp);
}
#else
bool target::soft_step() { return sys::call(svc::kSlotTarget + id, abi::Method::SetStep, 1) == abi::Status::Ok; }
#endif

// ---- 停點：那支服務的除錯設定頁。它重啟時 z-init 會清掉，所以這裡留一份 ----
void target::write_stops() {
    svc::Debug& d = settings(id);
    d.enabled = 0;
    svc::fence();
    for (uint32_t i = 0; i < svc::kMaxStops; ++i) d.stop[i] = stops[i];
    svc::fence();
    d.enabled = has_stops();
}
trace::Ack target::set_stop(const char* what) {
    const int k = *what - '0';
    if (k < 1 || k > 5) return trace::Ack::BadRequest;
    svc::StopAt s = {};
    s.kind = svc::Stop(k);
    for (uint32_t i = 0; what[1 + i]; ++i) { if (i == sizeof s.name - 1) return trace::Ack::BadRequest; s.name[i] = what[1 + i]; }
    svc::StopAt* spare = nullptr;
    for (auto& at : stops) {
        if (at.kind == s.kind && eq(at.name, s.name)) return trace::Ack::Ok;
        if (at.kind == svc::Stop::None && !spare) spare = &at;
    }
    if (!spare) return trace::Ack::Full;
    *spare = s;
    write_stops();
    return trace::Ack::Ok;
}
trace::Ack target::clear_stop(const char* what) {
    for (auto& at : stops) if (!*what || (int(at.kind) == *what - '0' && eq(at.name, what + 1))) at = svc::StopAt{};
    write_stops();
    return trace::Ack::Ok;
}

// ---- 圖上的 state ----
void target::skipping() { // 看的人剛走，它才停下來
    if (!attach() || !read_regs()) return zt::post("error.regs");
    const uint64_t pc = reg[kPc];
    fix_pc();
    if (!changed && !stepping && status(id).stopped == svc::Stop::None && trap_at(kTrapPassed ? pc - kTrapLen : pc)) return zt::post("error.breakpoint"); // 程式裡真的有一條斷點指令
    stepping = false;
    zt::post(write_regs() ? "done" : "error.write");
}
void target::joining() {
    if (!attach()) return zt::post("error.absent");
    write_stops();
    zt::post("done");
}
void target::halted() {
    parked = attach() && read_regs();
    if (parked) { lift_all(); fix_pc(); }
    stepping = false;
    if (kind == abi::FaultKind::Break && status(id).stopped != svc::Stop::None) trace_stopped(id);
}
void target::resuming() {
    if (stepping && !(write_regs() && soft_step())) return zt::post("error.write");
    bool ok = write_regs();
    for (auto& b : breaks) if (b.wanted) ok = ok && put(b);
    if (!ok) lift_all();
    zt::post(ok ? "done" : "error.write");
}
void target::gone() { // 程式從原檔重來：放過的都不算了
    parked = changed = stepping = false;
    temp = Patch{};
    for (auto& b : breaks) b = Patch{};
    forget_pages();
}
void target::releasing() {
    if (parked) write_regs();
    parked = false;
    for (auto& b : breaks) b.wanted = false;
    if (!has_stops()) write_stops();
    sys::call(svc::kSlotTarget + id, abi::Method::SetStep, 0); // 正在跑的話停在下一步，由 skipping 放行
    zt::post(lift_all() ? "done" : "error.write");
    forget_pages();
}
