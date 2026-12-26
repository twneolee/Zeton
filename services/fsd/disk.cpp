// z-fsd — class disk：z-disk.scxml，一顆磁碟
#include "fsd.h"

ZT_CHART("z-disk.scxml")

bool disk::open(const char* who) {
    driver = who;
    session = zt::open("z-disk.scxml", this, number, who);
    return session >= 0;
}

bool disk::read(void* self, uint64_t sector, uint32_t count, uint8_t* to) {
    auto& d = *static_cast<::disk*>(self);
    constexpr uint32_t most = svc::kCallData / 512;
    const auto* data = reinterpret_cast<const uint64_t*>(zt::call_data(d.driver));
    while (count) {
        const uint32_t n = count < most ? count : most;
        rpc::blkd::transfer_reply a;
        if (zt::call<rpc::blkd::read>(d.driver, {.times = d.times, .count = n, .sector = sector}, a) != zt::Called::Ok) return false;
        if (a.result) { d.failed = a.result == rpc::blkd::RESULT_FAILED || a.result == rpc::blkd::RESULT_RANGE; return false; }
        for (uint32_t i = 0; i < n * 64; ++i) { const uint64_t v = data[i]; for (int k = 0; k < 8; ++k) to[i * 8 + unsigned(k)] = uint8_t(v >> (8 * k)); }
        to += n * 512;
        sector += n;
        count -= n;
    }
    return true;
}
disk::Look disk::look(fat::Table& t, char (&id)[21]) {
    if (const auto m = zt::get<msg::disk::ready>(); m.times) times = m.times;
    failed = false;
    rpc::blkd::info_reply a;
    if (zt::call<rpc::blkd::info>(driver, {.times = times}, a) != zt::Called::Ok || a.result) return Look::Gone;
    for (int i = 0; i < 21; ++i) id[i] = a.serial[i];
    sectors = a.sectors;
    const auto s = fat::read_table(source(), t);
    return s == fat::Status::Ok ? Look::Ok : s == fat::Status::Gone && !failed ? Look::Gone : Look::Bad;
}

void disk::scanning() {
    switch (look(table, serial)) {
    case Look::Ok: return zt::post("done");
    case Look::Gone: return zt::post("error.absent");
    case Look::Bad: return zt::post("error.table");
    }
}
void disk::attached() {
    for (uint32_t i = 0; i < table.count; ++i)
        for (volume& v : files().volumes) if (!v.used()) { v.found(this, table.part[i]); break; }
}
void disk::attached_exit() {
    for (volume& v : files().volumes) if (v.on_disk(this)) v.gone();
}
void disk::serving() {
    for (volume& v : files().volumes) if (v.on_disk(this)) v.again();
    files().retry();
}
void disk::verifying() {
    static fat::Table now; // 太大，不放在堆疊上
    char id[21];
    switch (look(now, id)) {
    case Look::Gone: return zt::post("error.absent");
    case Look::Bad: return zt::post("error.changed");
    case Look::Ok: break;
    }
    if (!fat::same_disk(now, table) || !zt::same(id, serial)) { zt::log("this is another disk, files on the old one are closed"); return zt::post("error.changed"); }
    zt::post("done");
}
