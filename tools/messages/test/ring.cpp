// event 通道和內容：對方亂寫 size、內容、位置，收的一邊都不能讀寫到外面（ASan 看著）；新舊定義互送
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <zeton/messages.h>
#include <zeton/service_abi.h>

using namespace zeton;
static int g_checks = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { std::printf("失敗：%s:%d %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

template <class... M> static uint64_t read_all(const svc::Body& b, msg::List<M...>) { // 當成每一種都讀一次
    uint64_t sum = 0;
    ([&] { M m = svc::unpack<M>(b); M::fields(m, [&](auto v, uint32_t) { sum += uint64_t(v); }); }(), ...);
    return sum;
}

int main() {
    auto ring = std::make_unique<svc::EventRing>();
    svc::EventRing& r = *ring;
    std::memset(static_cast<void*>(&r), 0, sizeof r);
    svc::EventRing::Entry e;

    // 照規矩送：填多少收多少；短的，沒說的欄位是 0；後面多的略過
    CHECK(svc::push(r, svc::RingOp::Event, svc::pack(msg::disk::ready{.disk = 7, .times = 0x12345678}), "disk.ready"));
    CHECK(svc::pop(r, e) == svc::Pop::Ok && e.size == 8 && !std::strcmp(e.name, "disk.ready"));
    CHECK(svc::unpack<msg::disk::ready>(e.body).disk == 7 && svc::unpack<msg::disk::ready>(e.body).times == 0x12345678);
    CHECK(svc::unpack<msg::disk::query>(e.body).disk == 7);
    CHECK(svc::push(r, svc::RingOp::Event, svc::pack(msg::disk::query{.disk = 9}), "disk.ready") && svc::pop(r, e) == svc::Pop::Ok && e.size == 2);
    CHECK(svc::unpack<msg::disk::ready>(e.body).disk == 9 && svc::unpack<msg::disk::ready>(e.body).times == 0);
    CHECK(svc::push(r, svc::RingOp::Event, {}, "x"));
    r.e[(r.head - 1) % svc::EventRing::kEntries].body[4] = 0xFF; // size 說 0，後面卻有東西：當成 0
    CHECK(svc::pop(r, e) == svc::Pop::Ok && svc::unpack<msg::disk::ready>(e.body).times == 0);
    CHECK(svc::push(r, svc::RingOp::Event, {}, "x"));
    r.e[(r.head - 1) % svc::EventRing::kEntries].size = 41;
    CHECK(svc::pop(r, e) == svc::Pop::Broken);
    char text[64];
    CHECK(svc::find_message(msg::kDefs, "disk.ready") && !svc::find_message(msg::kDefs, "disk.read") && !svc::find_message(msg::kDefs, "disk.ready2"));
    svc::format(*svc::find_message(msg::kDefs, "disk.ready"), svc::pack(msg::disk::ready{.disk = 1, .times = 3}).b, text, sizeof text);
    CHECK(!std::strcmp(text, "disk=1, times=3"));
    svc::format(*svc::find_message(msg::kDefs, "service.fault"), svc::pack(msg::service::fault{.service = 7, .kind = msg::service::FAULT_KIND_PAGE}).b, text, sizeof text);
    CHECK(!std::strcmp(text, "service=7, kind=PAGE"));
    svc::format(*svc::find_message(msg::kDefs, "service.fault"), svc::pack(msg::service::fault{.service = 7, .kind = 99}).b, text, sizeof text);
    CHECK(!std::strcmp(text, "service=7, kind=99")); // 不認得的印數字

    std::mt19937_64 rnd(1);
    uint64_t sum = 0, ok = 0, broken = 0;
    for (int i = 0; i < 200000; ++i) {
        r.head = uint32_t(rnd());
        r.tail = r.head + 0;
        for (int k = int(rnd() % 3) + 1; k--;) svc::push(r, svc::RingOp(rnd() % 12), svc::number(rnd()), "disk.ready");
        auto* raw = reinterpret_cast<uint8_t*>(&r);
        if (rnd() % 4 == 0) for (int k = 0; k < 8; ++k) raw[rnd() % sizeof r] = uint8_t(rnd()); // 哪裡都可能寫壞
        else {
            auto& at = r.e[(r.tail) % svc::EventRing::kEntries];
            if (rnd() % 2) at.size = uint8_t(rnd());
            for (uint8_t& b : at.body) b = uint8_t(rnd());
            if (rnd() % 8 == 0) at.len = uint8_t(rnd());
            if (rnd() % 8 == 0) for (char& c : at.name) c = char(rnd());
        }
        for (int k = 0; k < 40; ++k) {
            const svc::Pop p = svc::pop(r, e);
            if (p == svc::Pop::Empty) break;
            if (p == svc::Pop::Broken) { ++broken; svc::skip_all(r); break; }
            ++ok;
            CHECK(e.size <= svc::kBodyMax && std::strlen(e.name) < sizeof e.name);
            for (uint32_t b = e.size; b < svc::kBodyMax; ++b) if (e.body[b]) return std::printf("size 後面不是 0\n"), 1;
            const svc::Body body = svc::body_of(e);
            sum += read_all(body, msg::WithFields{}) + svc::number_of(e);
            for (const auto& m : msg::kDefs) sum += svc::format(m, body.b, text, uint32_t(rnd() % (sizeof text + 1)));
        }
    }
    std::printf("通道：亂寫 200000 次，收到 %llu 筆、擋下 %llu 次，沒有讀寫到外面（%d 項檢查，%llx）\n", (unsigned long long)ok, (unsigned long long)broken, g_checks, (unsigned long long)sum);
    CHECK(ok > 10000 && broken > 10000);
    return 0;
}
