// .zeton.messages（zeton/message_table.h）：工具寫的讀得回來、和編好的定義一樣；改壞的不能讀到外面（ASan 看著），讀得過的內容都在範圍裡
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <vector>
#include <zeton/message_table.h>
#include <zeton/messages.h>

using namespace zeton;
static int g_checks = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { std::printf("失敗：%s:%d %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

int main(int, char** argv) {
    std::ifstream f(argv[1], std::ios::binary);
    const std::vector<char> all{std::istreambuf_iterator<char>(f), {}};
    static svc::MessageInfo m;
    char text[256];
    int known = 0, own = 0;
    svc::MessageTable t(all.data(), all.size());
    while (t.next(m)) {
        const auto* d = svc::find_message(msg::kDefs, m.def.event);
        if (!d) { ++own; CHECK(!std::strcmp(m.def.event, "extra.report") && svc::format(m.def, svc::Body{{7, 0, 0, 0, 1}, 5}.b, text, sizeof text) && !std::strcmp(text, "step=7, good=1")); continue; }
        ++known;
        CHECK(d->count == m.def.count && d->key == m.def.key && svc::compatible(*d, m.def));
        svc::Body b;
        for (uint32_t i = 0; i < svc::kBodyMax; ++i) b.b[i] = uint8_t(i % 3);
        char want[256];
        svc::format(*d, b.b, want, sizeof want);
        svc::format(m.def, b.b, text, sizeof text);
        CHECK(!std::strcmp(text, want)); // 名稱、enum 都一樣
    }
    CHECK(t.good() && t.bytes() == all.size() && known > 10 && own == 1);
    const svc::FieldDef u32{"a", svc::FieldType::U32, 0, nullptr}, u64{"a", svc::FieldType::U64, 0, nullptr}, two[] = {{"b", svc::FieldType::U32, 0, nullptr}, {"c", svc::FieldType::U8, 4, nullptr}};
    CHECK(svc::compatible({"x", &u32, 1, -1}, {"x", two, 2, -1}) && !svc::compatible({"x", &u32, 1, -1}, {"x", &u64, 1, -1}) && !svc::compatible({"x", &u32, 1, 0}, {"x", two, 2, -1}));

    std::mt19937 r(1);
    int passed = 0;
    for (int n = 0; n < 200000; ++n) {
        const size_t size = n % 4 ? all.size() : r() % (all.size() + 1);
        auto bad = std::make_unique<char[]>(size); // 剛好這麼大：多讀一個 byte 就抓到
        std::memcpy(bad.get(), all.data(), size);
        for (unsigned k = r() % 4 + 1; k && size; --k) bad[r() % 3 ? r() % size : r() % (size < 64 ? size : 64)] = char(r());
        svc::MessageTable x(bad.get(), size);
        while (x.next(m)) {
            for (int i = 0; i < m.def.count; ++i) CHECK(m.field[i].at < svc::kBodyMax);
            svc::format(m.def, svc::Body{}.b, text, sizeof text);
        }
        passed += x.good();
    }
    std::printf("執行檔帶的定義：%d 個讀得回來；改壞 200000 次都停得下來（%d 次改到不要緊的地方），%d 項檢查\n", known + own, passed, g_checks);
}
