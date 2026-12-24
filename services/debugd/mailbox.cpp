// class mailbox：z-mailbox.scxml，主機（模擬器面板、SCXML 編輯器）送來的命令
//
// P3 以前信箱由核心的 bdm 讀，說的是服務的才放進共用頁（zeton/abi.h 的 HostMail），做完把回答寫在同一頁。
#include "debugd.h"

ZT_CHART("z-mailbox.scxml")
mailbox g_mailbox;
static abi::HostMail& page() { return *reinterpret_cast<abi::HostMail*>(svc::kKlogVa + abi::HostMail::kOffset); }

void mailbox::tick() {
    if (page().state != abi::HostMail::Asked || !zt::in(session, "idle")) return;
    static const char* const events[] = {nullptr, "host.reload", "host.event", "host.stop.set", "host.stop.clear", "host.continue"};
    const uint32_t cmd = page().cmd, len = page().len;
    uint32_t n = 0;
    for (; n < len && n < sizeof text - 1; ++n) text[n] = page().text[n];
    text[n] = 0;
    uint32_t sep = 0;
    while (sep < n && text[sep]) ++sep;
    body = sep < n ? sep + 1 : n;
    id = find_service(text, sep);
    zt::post_to(session, n == len && cmd >= 1 && cmd <= 5 ? events[cmd] : "host.unknown");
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
void mailbox::reloading() { // 原文太大，共用頁放不下：等 P3 自己讀信箱
    answer = trace::Ack::LoadFailed;
    zt::post("reload.failed");
}
void mailbox::answering() {
    page().ack = uint32_t(answer);
    svc::fence();
    page().state = abi::HostMail::Answered;
    zt::post("done");
}
