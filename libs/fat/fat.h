// Zeton libs/fat — 讀分區表（GPT、MBR）和 FAT32，唯讀（階段二 §9.2）
//
// 磁碟上的東西一律不可信：每個數字都檢查範圍，叢集鏈最多走「叢集個數」步，繞圈會停下來。不配置記憶體。
// 讀不到（磁碟在重設、被拔掉）是 Gone，和內容壞了（Damaged）分開：Gone 可以等它回來再做一次，結果一樣。
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace fat {

enum class Status : uint8_t { Ok, Gone, Damaged, Format, NotFound, Kind }; // Format：不是我們認得的；Kind：要檔案卻是資料夾，或反過來

struct Source {                              // 一顆磁碟，一個 sector 512 bytes
    void* ctx;
    bool (*read)(void* ctx, uint64_t sector, uint32_t count, uint8_t* to); // false = 讀不到
    uint64_t sectors;
};

struct Part {
    uint64_t first, count;
    bool esp;                                // EFI 系統分割區
    char name[37];                           // GPT 才有；不是 ASCII 的字換成 ?
};
struct Table {
    uint8_t id[16];                          // GPT：磁碟的 GUID；MBR：4 個 byte 的簽章
    uint32_t sum;                            // 整張表的 CRC32：核對是不是同一顆
    uint32_t count;
    Part part[8];                            // 只看前 8 個有用到的
};
Status read_table(const Source& disk, Table& out);
bool same_disk(const Table& a, const Table& b);
uint32_t crc32(const uint8_t* p, size_t n, uint32_t before = 0);

struct Entry {
    char name[256];                          // UTF-8；太長的截掉（FAT 最多 255 個 UTF-16）
    bool folder;
    uint32_t cluster, size;
    uint32_t date;                           // 年 << 16 | 月 << 8 | 日
};
struct Dir { uint32_t cluster = 0, offset = 0, steps = 0; }; // 讀到哪裡：同一個資料夾一直往下讀
struct File { uint32_t first = 0, size = 0, cluster = 0, index = 0; }; // cluster 是第 index 個叢集：往後讀不用從頭走

class Volume {
  public:
    Status mount(const Source& disk, const Part& part); // 認不得 = Format；像 FAT32 但數字不合理 = Damaged
    bool dirty() const { return dirty_; }               // 上次沒有好好卸載
    const char* label() const { return label_; }
    Dir root() const { return {root_, 0, 0}; }
    Status next(Dir& d, Entry& out);                    // 沒有了 = NotFound。. 和 .. 不給
    Status find(const char* path, Entry& out);          // "Zeton/services"；空的 = 最上層。大小寫都可以
    Status read(File& f, uint64_t offset, uint32_t count, uint8_t* to, uint32_t& got);
  private:
    Status follow(uint32_t cluster, uint32_t& next);    // next = 0：到底了
    Status sector(uint64_t s, const uint8_t*& at);      // 讀一個，記著上次的
    uint64_t start(uint32_t cluster) const { return data_ + uint64_t(cluster - 2) * per_; }
    bool good(uint32_t cluster) const { return cluster >= 2 && cluster < clusters_ + 2; }
    Source disk_{};
    uint64_t first_ = 0, fat_ = 0, data_ = 0;
    uint32_t per_ = 0, clusters_ = 0, root_ = 0;
    bool dirty_ = false;
    char label_[12] = {};
    uint64_t have_[2] = {~0ull, ~0ull};                 // [0] FAT、[1] 資料夾
    alignas(8) uint8_t cache_[2][512] = {};
};

} // namespace fat
