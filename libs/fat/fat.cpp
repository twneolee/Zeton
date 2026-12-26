// Zeton libs/fat（說明見 fat.h）
#include "fat.h"

namespace fat {

namespace {
uint32_t u16(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
uint32_t u32(const uint8_t* p) { return u16(p) | u16(p + 2) << 16; }
uint64_t u64(const uint8_t* p) { return u32(p) | uint64_t(u32(p + 4)) << 32; }
bool same(const uint8_t* a, const uint8_t* b, size_t n) { for (size_t i = 0; i < n; ++i) if (a[i] != b[i]) return false; return true; }
char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
constexpr uint8_t kEsp[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};
// UTF-16 → UTF-8。放不下就停；回傳寫到哪裡
struct Utf8 {
    char* out;
    size_t cap, n = 0;
    uint32_t high = 0;
    void put(uint32_t c) {
        if (c >= 0xD800 && c < 0xDC00) { high = c; return; }
        if (c >= 0xDC00 && c < 0xE000) c = high ? 0x10000 + ((high - 0xD800) << 10) + (c - 0xDC00) : '?';
        high = 0;
        if (c < 32 || c == 127) c = '?';     // 控制碼不能印出去
        uint8_t b[4];
        size_t k = 0;
        if (c < 0x80) b[k++] = uint8_t(c);
        else if (c < 0x800) { b[k++] = uint8_t(0xC0 | c >> 6); b[k++] = uint8_t(0x80 | (c & 63)); }
        else if (c < 0x10000) { b[k++] = uint8_t(0xE0 | c >> 12); b[k++] = uint8_t(0x80 | (c >> 6 & 63)); b[k++] = uint8_t(0x80 | (c & 63)); }
        else { b[k++] = uint8_t(0xF0 | c >> 18); b[k++] = uint8_t(0x80 | (c >> 12 & 63)); b[k++] = uint8_t(0x80 | (c >> 6 & 63)); b[k++] = uint8_t(0x80 | (c & 63)); }
        if (n + k >= cap) { cap = n + 1; return; } // 一個字不切一半
        for (size_t i = 0; i < k; ++i) out[n++] = char(b[i]);
    }
    void end() { out[n < cap ? n : cap - 1] = 0; }
};
} // namespace

uint32_t crc32(const uint8_t* p, size_t n, uint32_t before) {
    uint32_t c = ~before;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320 ^ (c >> 1) : c >> 1; }
    return ~c;
}

// ---- 分區表 ----
static bool fits(uint64_t first, uint64_t count, uint64_t sectors) { return count && first && first < sectors && count <= sectors - first; }
static Status read_gpt(const Source& disk, uint64_t at, Table& t) {
    uint8_t h[512], b[512];
    if (at >= disk.sectors) return Status::Damaged;
    if (!disk.read(disk.ctx, at, 1, h)) return Status::Gone;
    const uint32_t size = u32(h + 12), entries = u32(h + 80), each = u32(h + 84);
    if (u64(h) != 0x5452415020494645ull || size < 92 || size > 512 || u64(h + 24) != at) return Status::Damaged; // "EFI PART"
    const uint32_t want = u32(h + 16);
    for (int i = 0; i < 4; ++i) h[16 + i] = 0;
    if (crc32(h, size) != want) return Status::Damaged;
    if (each != 128 || !entries || entries > 256) return Status::Damaged;
    const uint64_t from = u64(h + 72), sectors = (entries + 3) / 4;
    if (from < 2 || from >= disk.sectors || sectors > disk.sectors - from) return Status::Damaged;
    uint32_t sum = 0;
    t.count = 0;
    for (uint32_t i = 0; i < entries; ++i) {
        if (i % 4 == 0) {
            if (!disk.read(disk.ctx, from + i / 4, 1, b)) return Status::Gone;
            const uint32_t left = entries - i;
            sum = crc32(b, left < 4 ? left * 128 : 512, sum);
        }
        const uint8_t* e = b + i % 4 * 128;
        bool used = false;
        for (int k = 0; k < 16; ++k) used |= e[k] != 0;
        if (!used || t.count == sizeof t.part / sizeof *t.part) continue;
        const uint64_t first = u64(e + 32), last = u64(e + 40);
        if (last < first || !fits(first, last - first + 1, disk.sectors)) return Status::Damaged;
        Part& p = t.part[t.count++];
        p.first = first;
        p.count = last - first + 1;
        p.esp = same(e, kEsp, 16);
        size_t n = 0;
        for (; n < 36; ++n) {
            const uint32_t c = u16(e + 56 + n * 2);
            if (!c) break;
            p.name[n] = c >= ' ' && c < 127 ? char(c) : '?';
        }
        p.name[n] = 0;
    }
    if (sum != u32(h + 88)) return Status::Damaged;
    for (int i = 0; i < 16; ++i) t.id[i] = h[56 + i];
    t.sum = sum;
    return Status::Ok;
}
static bool looks_fat(const uint8_t* b) { return (b[0] == 0xEB || b[0] == 0xE9) && u16(b + 11) == 512 && b[13] && !(b[13] & (b[13] - 1)) && u16(b + 14); }
Status read_table(const Source& disk, Table& t) {
    t = Table{};
    uint8_t b[512];
    if (disk.sectors < 64) return Status::Format;
    if (!disk.read(disk.ctx, 0, 1, b)) return Status::Gone;
    if (u16(b + 510) != 0xAA55) return Status::Format;
    bool gpt = false, mbr = !looks_fat(b); // 整顆就是一個 FAT（沒有分區表的隨身碟）：開頭也有 0xAA55
    for (int i = 0; i < 4; ++i) gpt |= b[446 + i * 16 + 4] == 0xEE;
    if (gpt) {
        const Status s = read_gpt(disk, 1, t);
        return s == Status::Damaged ? read_gpt(disk, disk.sectors - 1, t) : s; // 備份在最後一個
    }
    for (int i = 0; i < 4; ++i) t.id[i] = b[440 + i];
    t.sum = crc32(b, 512);
    if (!mbr) {
        t.part[t.count++] = {0, disk.sectors, false, {}};
        return Status::Ok;
    }
    for (int i = 0; i < 4; ++i) {
        const uint8_t* e = b + 446 + i * 16;
        const uint8_t type = e[4];
        if (!type || type == 5 || type == 0xF) continue; // 延伸分區還不看
        if ((e[0] & 0x7F) || !fits(u32(e + 8), u32(e + 12), disk.sectors)) return Status::Damaged;
        t.part[t.count++] = {u32(e + 8), u32(e + 12), type == 0xEF, {}};
    }
    return Status::Ok;
}
bool same_disk(const Table& a, const Table& b) { return a.sum == b.sum && a.count == b.count && same(a.id, b.id, 16); }

// ---- FAT32 ----
Status Volume::sector(uint64_t s, const uint8_t*& at) {
    const int k = s >= data_;                // FAT 和資料夾各記一個，才不會互相趕走
    if (have_[k] != s) {
        have_[k] = ~0ull;
        if (!disk_.read(disk_.ctx, s, 1, cache_[k])) return Status::Gone;
        have_[k] = s;
    }
    at = cache_[k];
    return Status::Ok;
}
Status Volume::mount(const Source& disk, const Part& part) {
    *this = Volume{};
    disk_ = disk;
    first_ = part.first;
    uint8_t b[512];
    if (!disk.read(disk.ctx, first_, 1, b)) return Status::Gone;
    if (u16(b + 510) != 0xAA55 || !looks_fat(b)) return Status::Format;
    const uint32_t reserved = u16(b + 14), fats = b[16], each = u32(b + 36);
    if (u16(b + 17) || u16(b + 22)) return Status::Format; // FAT12、FAT16
    per_ = b[13];
    const uint64_t total = u16(b + 19) ? u16(b + 19) : u32(b + 32);
    if (!fats || fats > 2 || !each || !total || total > part.count) return Status::Damaged;
    const uint64_t before = reserved + uint64_t(fats) * each;
    if (before >= total || (total - before) / per_ < 1) return Status::Damaged;
    const uint64_t n = (total - before) / per_;
    clusters_ = n > 0x0FFFFFF4 ? 0x0FFFFFF4 : uint32_t(n);
    if ((uint64_t(clusters_) + 2 + 127) / 128 > each) clusters_ = uint32_t(uint64_t(each) * 128 - 2); // FAT 記不下的不算
    // 開了鏡像以外的寫法：現在用哪一份 FAT
    const uint32_t active = u16(b + 40) & 0x80 ? u16(b + 40) & 0xF : 0;
    if (active >= fats) return Status::Damaged;
    fat_ = first_ + reserved + uint64_t(active) * each;
    data_ = first_ + before;
    root_ = u32(b + 44) & 0x0FFFFFFF;
    if (!good(root_)) return Status::Damaged;
    for (int i = 0; i < 11; ++i) label_[i] = char(b[71 + i] >= ' ' && b[71 + i] < 127 ? b[71 + i] : ' ');
    for (int i = 10; i >= 0 && label_[i] == ' '; --i) label_[i] = 0;
    const uint8_t* f;
    if (const Status s = sector(fat_, f); s != Status::Ok) return s;
    dirty_ = !(u32(f + 4) >> 27 & 1);        // 1 = 好好卸載過
    return Status::Ok;
}
Status Volume::follow(uint32_t c, uint32_t& next) {
    const uint8_t* f;
    if (!good(c)) return Status::Damaged;
    if (const Status s = sector(fat_ + c / 128, f); s != Status::Ok) return s;
    next = u32(f + c % 128 * 4) & 0x0FFFFFFF;
    if (next >= 0x0FFFFFF8) { next = 0; return Status::Ok; }
    return good(next) ? Status::Ok : Status::Damaged; // 0 = 空的、1、壞軌：都不該出現在鏈裡
}
Status Volume::next(Dir& d, Entry& out) {
    Utf8 name{out.name, sizeof out.name};
    uint16_t part[20][13];                   // 長檔名倒著放：最後一段先來
    uint32_t want = 0, pieces = 0;           // want：還差哪一段
    uint8_t sum = 0;
    if (!d.cluster) return Status::NotFound;
    if (!good(d.cluster) || d.offset > per_ * 512u || d.offset % 32) return Status::Damaged;
    for (;;) {
        if (d.offset == per_ * 512u) {
            uint32_t n;
            if (const Status s = follow(d.cluster, n); s != Status::Ok) return s;
            if (!n) { d.cluster = 0; return Status::NotFound; }
            if (++d.steps > clusters_ || d.steps > 65536) return Status::Damaged; // 繞圈，或大得不像話
            d.cluster = n;
            d.offset = 0;
        }
        const uint8_t* e;
        if (const Status s = sector(start(d.cluster) + d.offset / 512, e); s != Status::Ok) return s;
        e += d.offset % 512;
        if (!e[0]) { d.cluster = 0; return Status::NotFound; }
        d.offset += 32;
        if (e[0] == 0xE5) { want = pieces = 0; continue; }
        if ((e[11] & 0x3F) == 0x0F) {        // 長檔名的一段
            const uint32_t n = e[0] & 0x1F;
            if (e[0] & 0x40) { pieces = want = n <= 20 ? n : 0; sum = e[13]; }
            if (!n || n != want || e[13] != sum) { want = pieces = 0; continue; }
            static constexpr uint8_t at[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
            for (int i = 0; i < 13; ++i) part[n - 1][i] = uint16_t(u16(e + at[i]));
            --want;
            continue;
        }
        const bool is_long = pieces && !want;
        uint8_t have = 0;
        for (int i = 0; i < 11; ++i) have = uint8_t((have & 1 ? 0x80 : 0) + (have >> 1) + e[i]);
        const uint32_t count = is_long && have == sum ? pieces : 0;
        want = pieces = 0;
        if (e[11] & 8 || e[0] == '.') continue; // 磁碟名稱、. 和 ..
        if (count) {
            for (uint32_t i = 0; i < count * 13; ++i) { const uint32_t c = part[i / 13][i % 13]; if (!c) break; name.put(c); }
        } else {
            for (int i = 0; i < 11; ++i) {
                if (i == 8 && e[8] != ' ') name.put('.');
                uint32_t c = !i && e[0] == 5 ? 0xE5 : e[i];
                if (c == ' ') continue;
                if (e[12] & (i < 8 ? 8 : 16)) c = uint8_t(lower(char(c)));
                name.put(c < 128 ? c : '?');
            }
        }
        name.end();
        if (!out.name[0]) continue;
        out.folder = e[11] & 0x10;
        out.cluster = (u16(e + 20) << 16 | u16(e + 26)) & 0x0FFFFFFF;
        out.size = out.folder ? 0 : u32(e + 28);
        const uint32_t day = u16(e + 24);
        out.date = (day >> 5 & 15) && (day & 31) ? (1980 + (day >> 9)) << 16 | (day >> 5 & 15) << 8 | (day & 31) : 0;
        return Status::Ok;
    }
}
Status Volume::find(const char* path, Entry& out) {
    out = Entry{};
    out.folder = true;
    out.cluster = root_;
    for (;;) {
        while (*path == '/') ++path;
        if (!*path) return Status::Ok;
        if (!out.folder) return Status::NotFound;
        Dir d{out.cluster ? out.cluster : root_, 0, 0};
        for (;;) {
            if (const Status s = next(d, out); s != Status::Ok) return s;
            const char *a = out.name, *b = path;
            while (*a && lower(*a) == lower(*b)) ++a, ++b;
            if (!*a && (!*b || *b == '/')) { path = b; break; }
        }
        if (out.folder && out.cluster && !good(out.cluster)) return Status::Damaged;
    }
}
Status Volume::read(File& f, uint64_t offset, uint32_t count, uint8_t* to, uint32_t& got) {
    got = 0;
    if (offset >= f.size) return Status::Ok;
    if (count > f.size - offset) count = uint32_t(f.size - offset);
    const uint32_t bytes = per_ * 512;
    alignas(8) uint8_t b[512];
    while (count) {
        const uint32_t want = uint32_t(offset / bytes);
        if (!f.cluster || f.index > want) { f.cluster = f.first; f.index = 0; }
        if (!good(f.cluster) || want >= clusters_) return Status::Damaged; // 比整個分區還大
        while (f.index < want) {
            uint32_t n;
            if (const Status s = follow(f.cluster, n); s != Status::Ok) return s;
            if (!n) return Status::Damaged;  // 鏈比大小短
            f.cluster = n;
            ++f.index;
        }
        const uint32_t in = uint32_t(offset % bytes);
        const uint64_t at = start(f.cluster) + in / 512;
        uint32_t n;
        if (in % 512 || count < 512) {       // 頭尾不滿一個 sector 的
            n = 512 - in % 512;
            if (n > count) n = count;
            if (!disk_.read(disk_.ctx, at, 1, b)) return Status::Gone;
            for (uint32_t i = 0; i < n; ++i) to[i] = b[in % 512 + i];
        } else {
            n = bytes - in < count ? bytes - in : count / 512 * 512;
            while (n < count / 512 * 512 && f.index + 1 < clusters_) { // 後面的叢集接著放：一次讀完
                uint32_t more;
                if (const Status s = follow(f.cluster, more); s != Status::Ok) return s;
                if (more != f.cluster + 1) break; // 不連續，或到底了：下一輪再看
                f.cluster = more;
                ++f.index;
                const uint32_t left = count / 512 * 512 - n;
                n += left < bytes ? left : bytes;
            }
            if (!disk_.read(disk_.ctx, at, n / 512, to)) return Status::Gone;
        }
        to += n;
        offset += n;
        count -= n;
        got += n;
    }
    return Status::Ok;
}

} // namespace fat
