// class mailbox：z-mailbox.scxml，主機（模擬器面板、SCXML 編輯器）送來的命令
//
// 命令在 trace 裝置的信箱（zeton/trace.h）。沒有這個裝置的機器，z-init 的驗收把同樣的命令放在共用頁（zeton/abi.h 的 HostMail）。
#include "debugd.h"

ZT_CHART("z-mailbox.scxml")
mailbox g_mailbox;
static abi::HostMail& page() { return *reinterpret_cast<abi::HostMail*>(svc::kKlogVa + abi::HostMail::kOffset); }
static volatile uint32_t& device_reg(uint32_t off) { return *reinterpret_cast<volatile uint32_t*>(svc::kTraceVa + off); }

void mailbox::tick() {
    if (!zt::in(session, "idle")) return;
    if (page().state == abi::HostMail::Asked) {
        device = false;
        take(page().cmd, page().len, [](uint32_t i) { return i <= abi::HostMail::kTextMax ? char(page().text[i]) : '\0'; });
    } else if (dir().trace && device_reg(trace::kCmdReg)) {
        device = true;
        take(device_reg(trace::kCmdReg), device_reg(trace::kLenReg), [](uint32_t) { return char(*reinterpret_cast<volatile uint8_t*>(svc::kTraceVa + trace::kPayloadReg)); });
    }
}
// 內容：服務名稱 '\0' 其他。換狀態圖的原文很長，直接放到要交給 z-init 的地方
void mailbox::take(uint32_t cmd, uint32_t len, char (*next)(uint32_t)) {
    static const char* const events[] = {nullptr, "host.reload", "host.event", "host.stop.set", "host.stop.clear", "host.continue"};
    constexpr uint32_t kStage = svc::kStagePages * 4096;
    const bool chart = cmd == uint32_t(trace::Command::Reload);
    bool fits = len < (chart ? kStage : sizeof text);
    uint32_t n = 0, sep = 0;
    bool named = false;
    size = 0;
    for (uint32_t i = 0; fits && i < len; ++i) {
        const char c = next(i);
        if (named && chart) { reinterpret_cast<char*>(svc::kStageVa)[size++] = c; continue; }
        if (n == sizeof text - 1) { fits = false; break; }
        text[n++] = c;
        if (!c && !named) { named = true; sep = n - 1; }
    }
    text[n] = 0;
    if (!named) sep = n;
    body = named ? sep + 1 : n;
    id = find_service(text, sep);
    zt::post_to(session, fits && cmd >= 1 && cmd <= 5 ? events[cmd] : "host.unknown");
}

void mailbox::result(trace::Ack a) {
    static const char* const events[] = {"done", "error.request", "error.unknown", "error.reload", "error.full", "error.denied", "error.busy", "error.running"};
    answer = a;
    zt::post(events[uint32_t(a)]);
}
bool mailbox::known() {
    if (id >= 0 && uint32_t(id) != zt::id()) return true;
    result(id < 0 ? trace::Ack::NoModule : trace::Ack::Denied);
    return false;
}
void mailbox::sending() {
    if (id < 0) return result(trace::Ack::NoModule);
    uint64_t w[6] = {};
    for (uint32_t i = 0; text[body + i]; ++i) { if (i == 47) return result(trace::Ack::BadRequest); w[i / 8] |= uint64_t(uint8_t(text[body + i])) << (8 * (i % 8)); }
    result(ask(svc::DebugOp::Event, uint32_t(id), w[0], w[1], w[2], w[3], w[4], w[5]) ? trace::Ack::Ok : trace::Ack::BadRequest);
}
void mailbox::arming() {
    if (!known()) return;
    target& t = target::of(uint32_t(id));
    result(t.open() ? t.set_stop(text + body) : trace::Ack::Full);
}
void mailbox::clearing() { if (known()) result(target::of(uint32_t(id)).clear_stop(text + body)); }
void mailbox::continuing() {
    if (!known()) return;
    target& t = target::of(uint32_t(id));
    result(t.watchers & kGdb ? trace::Ack::Busy : t.halted_now() ? trace::Ack::Ok : trace::Ack::Running);
}
void mailbox::reloading() {
    const bool ok = id >= 0 && uint32_t(id) != zt::id() && ask(svc::DebugOp::Reload, uint32_t(id), size);
    if (ok) trace_chart(uint32_t(id), g_answer, size);
    answer = ok ? trace::Ack::Ok : id < 0 ? trace::Ack::NoModule : trace::Ack::LoadFailed;
    zt::post(ok ? "reload.ok" : "reload.failed");
}
void mailbox::answering() {
    if (device) device_reg(trace::kAckReg) = uint32_t(answer);
    else {
        page().ack = uint32_t(answer);
        svc::fence();
        page().state = abi::HostMail::Answered;
    }
    zt::post("done");
}
