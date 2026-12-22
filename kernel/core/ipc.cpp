// Zeton — IPC 初版：靜態端點表 + 環形佇列（單核、無排程器階段）
// TODO: 排程器完成後改為阻塞式 send/receive，並加入權限（capability）檢查。
#include <zeton/ipc.h>

namespace zeton::ipc {

namespace {
constexpr uint32_t kMaxEndpoints = 64;
constexpr uint32_t kQueueDepth = 32;

struct Endpoint {
    bool used;
    const char* owner;
    uint32_t head, tail;
    Message queue[kQueueDepth];
};

Endpoint g_eps[kMaxEndpoints];
} // namespace

void init() {
    for (auto& e : g_eps) { e.used = false; e.head = e.tail = 0; }
}

EndpointId create_endpoint(const char* owner_name) {
    for (uint32_t i = 1; i < kMaxEndpoints; ++i) {
        if (!g_eps[i].used) {
            g_eps[i].used = true;
            g_eps[i].owner = owner_name;
            g_eps[i].head = g_eps[i].tail = 0;
            return i;
        }
    }
    return kInvalidEndpoint;
}

Status send(const Message& m) {
    if (m.to == kInvalidEndpoint || m.to >= kMaxEndpoints || !g_eps[m.to].used) return Status::NoEndpoint;
    Endpoint& e = g_eps[m.to];
    uint32_t next = (e.tail + 1) % kQueueDepth;
    if (next == e.head) return Status::QueueFull;
    e.queue[e.tail] = m;
    e.tail = next;
    return Status::Ok;
}

Status receive(EndpointId ep, Message& out) {
    if (ep == kInvalidEndpoint || ep >= kMaxEndpoints || !g_eps[ep].used) return Status::NoEndpoint;
    Endpoint& e = g_eps[ep];
    if (e.head == e.tail) return Status::Empty;
    out = e.queue[e.head];
    e.head = (e.head + 1) % kQueueDepth;
    return Status::Ok;
}

} // namespace zeton::ipc
