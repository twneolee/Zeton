// z-fsd — class fsd：z-fsd.scxml，掛載表、開著的檔案。開檔、讀檔用 Call 進來（zeton/rpc/fsd.proto），不經過圖
#include "fsd.h"

ZT_CHART("z-fsd.scxml")

namespace api = rpc::fsd;
using fat::Status;

void fsd::empty() {
    static bool first = true;
    if (first) disks[0].open("z-blkd");
    first = false;
    retry();
}
void fsd::serving() { retry(); }
void fsd::serving_on_volume_mounted() { retry(); }
void fsd::serving_on_volume_lost() {
    for (const volume& v : volumes) if (v.mount[0]) return;
    zt::post("volumes.none");
}

// "/boot/Zeton/x" → 哪個分區、剩下的 "Zeton/x"。"/" → on = -1
uint8_t fsd::locate(const char* path, int& on, const char*& rest) {
    on = -1;
    while (*path == '/') ++path;
    rest = path;
    if (!*path) return api::RESULT_UNSPECIFIED;
    for (int i = 0; i < kMaxVolumes; ++i) {
        const char *a = volumes[i].mount, *b = path;
        if (!*a) continue;
        while (*a && *a == *b) ++a, ++b;
        if (*a || (*b && *b != '/')) continue;
        on = i;
        rest = b;
        return api::RESULT_UNSPECIFIED;
    }
    return api::RESULT_NOT_FOUND;
}
fsd::Open* fsd::handle(int client, uint32_t number) {
    for (Open& o : open_) if (number && o.number == number && o.client == client) return &o;
    return nullptr;
}
constexpr uint8_t kLater = 255; // 磁碟不在：先不回覆
static uint8_t result(Status s, volume& v) {
    switch (s) {
    case Status::Ok: return api::RESULT_UNSPECIFIED;
    case Status::NotFound: return api::RESULT_NOT_FOUND;
    case Status::Kind: return api::RESULT_KIND;
    case Status::Gone:
        if (v.where()->failed) { v.where()->failed = false; return api::RESULT_DAMAGED; }
        v.where()->lost();
        return kLater;
    default: return api::RESULT_DAMAGED;
    }
}
uint8_t fsd::do_open(int client, api::open_reply& a) {
    int on;
    const char* rest;
    if (const uint8_t no = locate(request_[client].open.path, on, rest)) return no;
    if (on < 0) return api::RESULT_KIND;
    volume& v = volumes[on];
    if (!v.where()->ready()) return kLater;
    fat::Entry e;
    if (const uint8_t no = result(v.files().find(rest, e), v)) return no;
    if (e.folder) return api::RESULT_KIND;
    for (int i = 0; i < kMaxFiles; ++i) {
        if (open_[i].number) continue;
        next_ = (next_ + 1) & 0xFFFFFF;
        open_[i] = {(next_ ? next_ : ++next_) << 4 | uint32_t(i), client, int8_t(on), v.round, {e.cluster, e.size, 0, 0}};
        a.file = open_[i].number;
        a.size = e.size;
        return api::RESULT_UNSPECIFIED;
    }
    return api::RESULT_BUSY;
}
uint8_t fsd::do_read(int client, api::read_reply& a) {
    const auto& q = request_[client].read;
    Open* o = handle(client, q.file);
    if (!o) return api::RESULT_HANDLE;
    volume& v = volumes[o->on];
    if (!v.mount[0] || v.round != o->round) return api::RESULT_GONE;
    if (!v.where()->ready()) return kLater;
    uint32_t got;
    const uint8_t r = result(v.files().read(o->file, q.offset, q.count < svc::kCallData ? q.count : svc::kCallData, zt::client_data(client), got), v);
    if (!r) a.count = got;
    return r;
}
uint8_t fsd::do_list(int client, api::list_reply& a) {
    const auto& q = request_[client].list;
    int on;
    const char* rest;
    if (const uint8_t no = locate(q.path, on, rest)) return no;
    if (on < 0) { // 有哪些掛載點
        uint32_t n = q.index;
        for (const volume& v : volumes) {
            if (!v.mount[0] || n--) continue;
            for (int i = 0; v.mount[i]; ++i) a.name[i] = v.mount[i];
            a.folder = true;
            return api::RESULT_UNSPECIFIED;
        }
        return api::RESULT_NOT_FOUND;
    }
    volume& v = volumes[on];
    if (!v.where()->ready()) return kLater;
    Cursor& c = cursor_[client];
    fat::Entry e;
    if (!q.index || c.index != q.index || c.on != on || c.round != v.round || !zt::same(c.path, q.path)) {
        c.on = -1;
        if (const uint8_t no = result(v.files().find(rest, e), v)) return no;
        if (!e.folder) return api::RESULT_KIND;
        for (int i = 0; i < 256; ++i) c.path[i] = q.path[i];
        c.index = 0;
        c.round = v.round;
        c.dir = *rest && e.cluster ? fat::Dir{e.cluster, 0, 0} : v.files().root();
        c.on = int8_t(on);
    }
    for (;;) {
        const fat::Dir before = c.dir;
        if (const uint8_t no = result(v.files().next(c.dir, e), v)) { if (no == kLater) c.dir = before; else c.on = -1; return no; }
        if (c.index++ == q.index) break;
    }
    for (int i = 0; i < 256; ++i) a.name[i] = e.name[i];
    a.folder = e.folder;
    a.size = e.size;
    a.date = e.date;
    return api::RESULT_UNSPECIFIED;
}
void fsd::run(int client) {
    const What what = waiting_[client];
    waiting_[client] = What::None;
    uint8_t r = 0;
    if (what == What::Open) { api::open_reply a; if ((r = a.result = do_open(client, a)) != kLater) zt::answer<api::open>(client, a); }
    else if (what == What::Read) { api::read_reply a; if ((r = a.result = do_read(client, a)) != kLater) zt::answer<api::read>(client, a); }
    else if (what == What::List) { static api::list_reply a; a = {}; if ((r = a.result = do_list(client, a)) != kLater) zt::answer<api::list>(client, a); }
    if (r == kLater) waiting_[client] = what;
}
void fsd::look() {
    if (!again_) return;
    again_ = false;
    for (int i = 0; i < int(svc::kMaxClients); ++i) if (waiting_[i] != What::None) run(i);
}
void fsd::start() {
    for (::disk& d : disks) (void)d;
    zt::serve<api::open>([](int c, const api::open_request& q) { files().request_[c].open = q; files().waiting_[c] = What::Open; files().run(c); });
    zt::serve<api::read>([](int c, const api::read_request& q) { files().request_[c].read = q; files().waiting_[c] = What::Read; files().run(c); });
    zt::serve<api::list>([](int c, const api::list_request& q) { files().request_[c].list = q; files().waiting_[c] = What::List; files().run(c); });
    zt::serve<api::close>([](int c, const api::close_request& q) {
        Open* o = files().handle(c, q.file);
        if (o) o->number = 0;
        zt::answer<api::close>(c, {.result = uint8_t(o ? api::RESULT_UNSPECIFIED : api::RESULT_HANDLE)});
    });
    zt::on_client_gone([](int c) { // 它開著的都關掉
        files().waiting_[c] = What::None;
        files().cursor_[c].on = -1;
        for (Open& o : files().open_) if (o.client == c) o.number = 0;
    });
    zt::poll([] { files().look(); }, 1000);
}

int main() {
    files().start();
    return zt::run<fsd>();
}
