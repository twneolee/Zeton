// libs/fat 的主機端測試：fat_test <映像> [次數]。整棵樹讀一次印出來（和 mtools 比），再隨機改壞 N 次：不能當掉、不能停不下來
#include "../fat.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>
using namespace fat;
static std::vector<uint8_t> g;
static uint64_t g_reads, g_fail_at = ~0ull;
static bool rd(void*, uint64_t s, uint32_t n, uint8_t* to) {
    if (s >= g.size() / 512 || n > g.size() / 512 - s) { std::fprintf(stderr, "讀到磁碟外面 %llu+%u\n", (unsigned long long)s, n); std::abort(); }
    if (++g_reads >= g_fail_at) return false;
    if (g_reads > 3000000) { std::fprintf(stderr, "停不下來\n"); std::abort(); }
    std::memcpy(to, g.data() + s * 512, n * 512);
    return true;
}
struct Seen { uint32_t files = 0, bytes = 0, sum = 0; bool gone = false; };
static void walk(Volume& v, Dir d, const std::string& path, int depth, bool print, Seen& seen, uint32_t& budget) {
    Entry e;
    for (Status s; (s = v.next(d, e)) == Status::Ok || s == Status::Damaged;) {
        if (s == Status::Damaged || !budget) return;
        --budget;
        if (std::strlen(e.name) > 255) std::abort();
        const std::string p = path + "/" + e.name;
        if (e.folder) { if (depth < 6) walk(v, {e.cluster, 0, 0}, p, depth + 1, print, seen, budget); continue; }
        File f{e.cluster, e.size, 0, 0};
        std::vector<uint8_t> b(61440);
        uint32_t sum = 0, got = 0;
        uint64_t at = 0;
        Status r;
        while ((r = v.read(f, at, uint32_t(b.size()), b.data(), got)) == Status::Ok && got && at < 8 << 20) { sum = crc32(b.data(), got, sum); at += got; }
        seen.gone |= r == Status::Gone;
        ++seen.files; seen.bytes += uint32_t(at); seen.sum ^= sum;
        if (print) std::printf("%08x %u %s\n", sum, unsigned(at), p.c_str());
    }
}
static Seen all(bool print) {
    Seen seen;
    g_reads = 0;
    Table t;
    const Source disk{nullptr, rd, g.size() / 512};
    if (read_table(disk, t) != Status::Ok) return seen;
    uint32_t budget = 3000;
    for (uint32_t i = 0; i < t.count; ++i) {
        Volume v;
        if (v.mount(disk, t.part[i]) != Status::Ok) continue;
        if (print) std::fprintf(stderr, "分區 %u：%s，esp=%d，%s，%s\n", i, t.part[i].name, t.part[i].esp, v.label(), v.dirty() ? "沒有好好卸載" : "乾淨");
        walk(v, v.root(), "", 0, print, seen, budget);
        Entry e;
        v.find("EFI/BOOT/nothing", e);
    }
    return seen;
}
int main(int argc, char** argv) {
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) return 2;
    std::fseek(f, 0, SEEK_END); g.resize(size_t(std::ftell(f))); std::rewind(f);
    if (std::fread(g.data(), 1, g.size(), f) != g.size()) return 2;
    std::fclose(f);
    const Seen good = all(argc < 3);
    if (!good.files) { std::puts("一個檔案都沒讀到"); return 1; }
    if (argc < 3) return 0;
    const std::vector<uint8_t> clean = g;
    std::mt19937_64 rng(1);
    // 改哪裡：分區表、BPB、FAT、資料夾都集中在前面
    int same = 0;
    for (int n = std::atoi(argv[2]); n--;) {
        std::vector<size_t> touched;
        const int hits = 1 + int(rng() % 8);
        for (int i = 0; i < hits; ++i) {
            static const size_t from[] = {440, 512, 1024, 1u << 20, (1u << 20) + 32 * 512, 0};
            const int k = int(rng() % 6);
            const size_t span[] = {72, 100, 256, 96, 4096, g.size() / 8};
            size_t at = from[k] + rng() % span[k];
            if (k == 5) at = clean[at] ? at : from[4] + rng() % 65536;
            g[at] = rng() & 1 ? uint8_t(rng()) : uint8_t(g[at] ^ 1u << rng() % 8);
            touched.push_back(at);
        }
        if (rng() % 3 == 0) { // 重算 GPT 的 CRC，壞掉的數字才走得到後面
            uint8_t* h = g.data() + 512;
            const uint32_t e = crc32(g.data() + 1024, 128 * 128);
            std::memcpy(h + 88, &e, 4); std::memset(h + 16, 0, 4);
            const uint32_t c = crc32(h, 92); std::memcpy(h + 16, &c, 4);
        }
        g_fail_at = rng() % 4 ? ~0ull : rng() % 200;
        const Seen s = all(false);
        same += s.files == good.files && s.sum == good.sum;
        for (size_t at : touched) g[at] = clean[at];
        std::memcpy(g.data(), clean.data(), 34 * 512);
    }
    g_fail_at = ~0ull;
    const Seen again = all(false);
    if (again.sum != good.sum || again.files != good.files) { std::puts("改回來以後不一樣"); return 1; }
    std::printf("%u 個檔案；隨機改壞 %s 次，都停得下來（其中 %d 次沒有影響）\n", good.files, argv[2], same);
}
