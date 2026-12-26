// z-fsd 內部：三張圖的 class。主圖 fsd 管掛載表和開著的檔案，disk 一顆磁碟一份，volume 一個分區一份（階段二 §9.2）。P5 只有讀
#pragma once
#include "../../libs/fat/fat.h"
#include <zeton/service.h>
#include <zeton/sys.h>

using namespace zeton;
class disk;

constexpr int kMaxVolumes = 8, kMaxFiles = 16;

class volume {
    int session = -1;
    ::disk* on = nullptr;
    fat::Part part{};
    fat::Volume fs;
    const char* why = "";
    bool waiting = false;                   // 檢查到一半磁碟不在了：等它回來再檢查一次
    void check();
    void release();                         // 放開掛載點

  public:
    char mount[12] = {};                    // "boot"、"data"、"vol1"；空的 = 沒有掛著
    uint32_t round = 0;                     // 第幾次掛上：變了，以前開的檔案就不能用
    bool used() const { return on; }
    bool on_disk(const ::disk* d) const { return on == d; }
    ::disk* where() const { return on; }
    fat::Volume& files() { return fs; }
    void found(::disk* d, const fat::Part& p); // 磁碟上有這個分區
    void gone();                            // 磁碟不在了
    void again();                           // 磁碟回來了
    const char* name() const { return part.name; }

    ZT_ENTER(volume, absent) { on = nullptr; release(); }
    ZT_ENTER(volume, checking) { check(); }
    ZT_ENTER(volume, repairing);
    ZT_ENTER(volume, mounted);
    ZT_ENTER(volume, unmounting);
    ZT_ENTER(volume, unmounted) { release(); }
    ZT_ENTER(volume, rejected);
};

class disk {
    const char* driver = "";
    int session = -1;
    uint32_t number = 1;                    // 驅動的第幾顆
    uint32_t times = 0;                     // 第幾次準備好：每個讀寫都帶著
    char serial[21] = {};
    fat::Table table{};
    uint64_t sectors = 0;
    enum class Look : uint8_t { Ok, Gone, Bad };
    Look look(fat::Table& t, char (&id)[21]); // 讀序號、大小、分區表
    static bool read(void* self, uint64_t sector, uint32_t count, uint8_t* to);

  public:
    bool failed = false;                    // 讀不到是因為裝置說這裡壞了，不是磁碟不在
    bool open(const char* driver);
    bool ready() const { return zt::in(session, "serving"); }
    void lost() { zt::post_to(session, "error.absent"); } // 讀到一半發現不在了
    fat::Source source() { return {this, read, sectors}; }
    void fill(msg::disk::query& m) { m.disk = number; }

    ZT_ENTER(disk, waiting) { zt::timeout(5000); }
    ZT_ENTER(disk, scanning);
    ZT_ENTER(disk, attached);
    ZT_EXIT(disk, attached);
    ZT_ENTER(disk, serving);
    ZT_ENTER(disk, paused) { zt::timeout(10000); }
    ZT_ENTER(disk, verifying);
    ZT_ENTER(disk, unusable) { zt::log("the partition table is damaged or not known, the disk is not used"); }
    ZT_ENTER(disk, absent) { zt::timeout(30000); }
    ZT_ON(disk, absent, timeout) { zt::timeout(30000); }
};

class fsd {
    struct Open { uint32_t number; int client; int8_t on; uint32_t round; fat::File file; } open_[kMaxFiles] = {}; // number = 0：沒在用
    uint32_t next_ = 0;
    // 每個客戶同時最多一個請求。磁碟在重設時先留著，回來再做一次
    enum class What : uint8_t { None, Open, Read, List } waiting_[svc::kMaxClients] = {};
    struct Request { rpc::fsd::open_request open; rpc::fsd::read_request read; rpc::fsd::list_request list; } request_[svc::kMaxClients];
    struct Cursor { char path[256]; uint32_t index; fat::Dir dir; int8_t on; uint32_t round; } cursor_[svc::kMaxClients] = {}; // 列到哪裡：接著要下一個時不用從頭
    bool again_ = false;

    void look();                            // 把留著的再做一次
    void run(int client);                   // 做得完就回覆，磁碟不在就留著
    uint8_t do_open(int client, rpc::fsd::open_reply& a);
    uint8_t do_read(int client, rpc::fsd::read_reply& a);
    uint8_t do_list(int client, rpc::fsd::list_reply& a);
    uint8_t locate(const char* path, int& on, const char*& rest);
    Open* handle(int client, uint32_t number);

  public:
    volume volumes[kMaxVolumes];
    ::disk disks[1];
    void start();
    void retry() { again_ = true; }

    ZT_ENTER(fsd, empty);
    ZT_ENTER(fsd, serving);
    ZT_ON(fsd, serving, volume_mounted);
    ZT_ON(fsd, serving, volume_lost);
};
inline fsd& files() { return zt::self<fsd>(); }
