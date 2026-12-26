// Zeton UEFI Loader — 主機端測試：假的 UEFI 韌體
//
// 把 loader 的 loader.cpp／console.cpp／splash.cpp（和 libs/scxml）用主機編譯器編進來，
// 提供一個最小的 UEFI：boot services、ConOut、序列埠、GOP（記憶體裡的 framebuffer）、
// 由主機目錄模擬的 ESP 檔案系統、記憶體地圖、ExitBootServices。
// loader 呼叫 zeton_loader_handoff（或卡在失敗迴圈的 Stall）時跳回這裡，檢查 BootInfo、kernel 放置位置、記憶體地圖，
// 並把 framebuffer 存成 PNG。
//
//   mock_uefi --esp <目錄> --scenario <名稱> [--png <輸出.png>] [--gop WxH|none] [--bgr] [--ebs-fail N]
//             [--expect-fail <事件>] [--expect-log <文字>]...
// 結束碼 0 = 通過。run.sh 跑全部情境。
#include "../../loader.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csetjmp>
#include <dirent.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <vector>

extern "C" EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE* st);

namespace {

// ---- 設定與紀錄 ----
std::string g_esp, g_esp2;          // 第二顆磁碟（開機管理程式測試用，可省略）
std::string g_roots[2];
uint32_t g_gop_w = 1280, g_gop_h = 800;
bool g_bgr = true;
int g_ebs_fail = 0;
bool g_serial = true;

std::string g_conout, g_serial_out;
bool g_exited = false;
uint64_t g_map_key = 1;
std::jmp_buf g_jmp;
enum class End { None, Handoff, Halt, Started } g_end = End::None;
std::string g_started;               // 開機管理程式最後 StartImage 的「disk<n>:<路徑>」
std::vector<std::string> g_fail_start, g_keys;
uint64_t g_fake_us = 0;
uint64_t g_entry = 0;
zeton::BootInfo* g_bi = nullptr;
std::vector<uefi::Range> g_ranges;
int g_ebs_calls = 0;

[[noreturn]] void die(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "FAIL: ");
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n--- ConOut ---\n%s\n--- serial ---\n%s\n", g_conout.c_str(), g_serial_out.c_str());
    va_end(ap);
    std::exit(1);
}

void need_bs(const char* what) {
    if (g_exited) die("ExitBootServices 之後還呼叫了 %s", what);
}

std::string ascii(const CHAR16* s) {
    std::string r;
    for (; s && *s; ++s) r += *s < 0x80 ? char(*s) : '?';
    return r;
}

// ---- 記憶體 ----
struct Alloc {
    uint64_t base, pages;
    uint32_t type;
    bool pool;
};
std::vector<Alloc> g_allocs;
bool g_occupied = false; // --occupy：kernel 的載入位址已經有人用

EFI_STATUS EFIAPI AllocatePages(EFI_ALLOCATE_TYPE t, EFI_MEMORY_TYPE type, UINTN pages, EFI_PHYSICAL_ADDRESS* addr) {
    need_bs("AllocatePages");
    if (type > EfiPersistentMemory) die("自訂的記憶體種類 0x%x：有的韌體會在 ExitBootServices 當掉", unsigned(type));
    void* want = t == AllocateAddress ? reinterpret_cast<void*>(*addr) : nullptr;
    int flags = MAP_PRIVATE | MAP_ANONYMOUS | (want ? MAP_FIXED_NOREPLACE : 0);
    void* p = mmap(want, pages * 4096, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
    if (p == MAP_FAILED || (want && p != want)) return EFI_NOT_FOUND;
    std::memset(p, 0xA5, pages * 4096); // 故意填垃圾：loader 要自己清 .bss、BootInfo
    *addr = reinterpret_cast<uint64_t>(p);
    g_allocs.push_back({*addr, pages, uint32_t(type), false});
    ++g_map_key;
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI FreePages(EFI_PHYSICAL_ADDRESS a, UINTN pages) {
    need_bs("FreePages");
    // UEFI 規格容許只還一部分（前段、後段、中間）；範圍一定要在同一次配置裡
    for (size_t i = 0; i < g_allocs.size(); ++i) {
        Alloc& al = g_allocs[i];
        if (al.pool || a < al.base || a >= al.base + al.pages * 4096) continue;
        uint64_t head = (a - al.base) / 4096;
        if ((a & 4095) || !pages || head + pages > al.pages) die("FreePages 範圍不符：配置 %llu 頁、從第 %llu 頁釋放 %llu 頁", (unsigned long long)al.pages, (unsigned long long)head, (unsigned long long)pages);
        munmap(reinterpret_cast<void*>(a), pages * 4096);
        Alloc tail{a + pages * 4096, al.pages - head - pages, al.type, false};
        if (head) al.pages = head;
        else g_allocs.erase(g_allocs.begin() + long(i));
        if (tail.pages) g_allocs.push_back(tail);
        ++g_map_key;
        return EFI_SUCCESS;
    }
    die("FreePages 釋放沒有配置過的 %llx", (unsigned long long)a);
}

EFI_STATUS EFIAPI AllocatePool(EFI_MEMORY_TYPE type, UINTN size, void** out) {
    need_bs("AllocatePool");
    EFI_PHYSICAL_ADDRESS a = 0;
    UINTN pages = (size + 4095) / 4096;
    if (EFI_ERROR(AllocatePages(AllocateAnyPages, type, pages, &a))) return EFI_OUT_OF_RESOURCES;
    g_allocs.back().pool = true;
    *out = reinterpret_cast<void*>(a);
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI FreePool(void* p) {
    need_bs("FreePool");
    for (size_t i = 0; i < g_allocs.size(); ++i)
        if (g_allocs[i].base == reinterpret_cast<uint64_t>(p) && g_allocs[i].pool) {
            munmap(p, g_allocs[i].pages * 4096);
            g_allocs.erase(g_allocs.begin() + long(i));
            ++g_map_key;
            return EFI_SUCCESS;
        }
    die("FreePool 釋放沒有配置過的 %p", p);
}

// 地圖：韌體自己的幾塊 + 每個配置（描述子大小故意比結構大，檢查 loader 有用 desc_size 前進）
constexpr UINTN kDescSize = sizeof(EFI_MEMORY_DESCRIPTOR) + 8;

EFI_STATUS EFIAPI GetMemoryMap(UINTN* size, EFI_MEMORY_DESCRIPTOR* map, UINTN* key, UINTN* desc_size, uint32_t* ver) {
    need_bs("GetMemoryMap");
    struct D { uint32_t type; uint64_t base, pages; };
    std::vector<D> ds = {{EfiConventionalMemory, 0x1000, 0x9F},
                         {EfiBootServicesData, 0x100000, 0x10},
                         {EfiBootServicesCode, 0x110000, 0x10},
                         {EfiLoaderCode, 0x7E00000, 0x2B}, // loader 自己的程式
                         {EfiACPIReclaimMemory, 0x7F00000, 0x20},
                         {EfiMemoryMappedIO, 0xFEC00000, 0x1}};
    for (auto& a : g_allocs) ds.push_back({a.type, a.base, a.pages});
    UINTN need = ds.size() * kDescSize;
    *desc_size = kDescSize;
    *ver = 1;
    *key = g_map_key;
    if (*size < need || !map) {
        *size = need;
        return EFI_BUFFER_TOO_SMALL;
    }
    *size = need;
    for (size_t i = 0; i < ds.size(); ++i) {
        auto* d = reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(reinterpret_cast<uint8_t*>(map) + i * kDescSize);
        std::memset(d, 0xEE, kDescSize);
        d->Type = ds[i].type;
        d->PhysicalStart = ds[i].base;
        d->VirtualStart = 0;
        d->NumberOfPages = ds[i].pages;
        d->Attribute = 0xF;
    }
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI ExitBootServices(EFI_HANDLE, UINTN key) {
    need_bs("ExitBootServices");
    ++g_ebs_calls;
    if (g_ebs_fail > 0) {
        --g_ebs_fail;
        ++g_map_key; // 模擬：中間有事件讓地圖變了
        return EFI_INVALID_PARAMETER;
    }
    if (key != g_map_key) die("ExitBootServices 的 map key 過期（%llu != %llu）：GetMemoryMap 之後又配置了記憶體", (unsigned long long)key, (unsigned long long)g_map_key);
    g_exited = true;
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI Stall(UINTN us) {
    // 1 秒以上的 Stall 只出現在失敗後的停機迴圈；短的是開機管理程式選單的輪詢
    if (us >= 1000000) {
        g_end = End::Halt;
        std::longjmp(g_jmp, 1);
    }
    g_fake_us += us;
    if (g_fake_us > 600ull * 1000000) die("選單等了 10 分鐘");
    return EFI_SUCCESS;
}
EFI_STATUS EFIAPI SetWatchdogTimer(UINTN, uint64_t, UINTN, CHAR16*) { return EFI_SUCCESS; }

// ---- 主控台、序列埠 ----
EFI_STATUS EFIAPI OutputString(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, const CHAR16* s) {
    need_bs("ConOut");
    g_conout += ascii(s);
    return EFI_SUCCESS;
}
EFI_STATUS EFIAPI ClearScreen(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*) { need_bs("ClearScreen"); return EFI_SUCCESS; }
EFI_STATUS EFIAPI EnableCursor(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, bool) { need_bs("EnableCursor"); return EFI_SUCCESS; }
EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL g_con{};

EFI_STATUS EFIAPI SerialWrite(EFI_SERIAL_IO_PROTOCOL*, UINTN* n, const void* buf) {
    need_bs("SerialIo.Write");
    g_serial_out.append(static_cast<const char*>(buf), *n);
    return EFI_SUCCESS;
}
EFI_SERIAL_IO_PROTOCOL g_ser{};

// ---- GOP ----
EFI_GRAPHICS_OUTPUT_MODE_INFORMATION g_mode_info{};
EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE g_mode{};
EFI_GRAPHICS_OUTPUT_PROTOCOL g_gop{};
std::vector<uint32_t> g_fb;

// ---- 檔案系統（主機目錄）----
struct File {
    EFI_FILE_PROTOCOL proto;
    std::string path; // 主機路徑
    std::string root; // 所在磁碟的根目錄
    bool dir;
    std::vector<uint8_t> data;
    uint64_t pos;
    std::vector<std::string> entries;
};

File* self(EFI_FILE_PROTOCOL* p) { return reinterpret_cast<File*>(p); }
EFI_FILE_PROTOCOL* make_file(const std::string& path, const std::string& root);

EFI_STATUS EFIAPI FOpen(EFI_FILE_PROTOCOL* p, EFI_FILE_PROTOCOL** out, const CHAR16* name, uint64_t mode, uint64_t) {
    need_bs("File.Open");
    if (mode != EFI_FILE_MODE_READ) die("loader 用寫入模式開檔");
    std::string n = ascii(name), base = n.size() && n[0] == '\\' ? self(p)->root : self(p)->path;
    for (char& c : n)
        if (c == '\\') c = '/';
    std::string full = base + "/" + n;
    struct stat sb;
    if (stat(full.c_str(), &sb) != 0) return EFI_NOT_FOUND;
    *out = make_file(full, self(p)->root);
    return EFI_SUCCESS;
}
EFI_STATUS EFIAPI FClose(EFI_FILE_PROTOCOL* p) { need_bs("File.Close"); delete self(p); return EFI_SUCCESS; }
EFI_STATUS EFIAPI FRead(EFI_FILE_PROTOCOL* p, UINTN* n, void* buf) {
    need_bs("File.Read");
    File* f = self(p);
    if (f->dir) {
        if (f->pos >= f->entries.size()) { *n = 0; return EFI_SUCCESS; }
        const std::string& e = f->entries[f->pos];
        UINTN need = 80 + (e.size() + 1) * 2;
        if (*n < need) { *n = need; return EFI_BUFFER_TOO_SMALL; }
        std::memset(buf, 0, need);
        auto* b = static_cast<uint8_t*>(buf);
        struct stat sb;
        stat((f->path + "/" + e).c_str(), &sb);
        uint64_t v = need;
        std::memcpy(b, &v, 8);
        v = uint64_t(sb.st_size);
        std::memcpy(b + 8, &v, 8);
        v = S_ISDIR(sb.st_mode) ? 0x10 : 0;
        std::memcpy(b + 72, &v, 8);
        auto* w = reinterpret_cast<CHAR16*>(b + 80);
        for (size_t i = 0; i < e.size(); ++i) w[i] = CHAR16(uint8_t(e[i]));
        *n = need;
        ++f->pos;
        return EFI_SUCCESS;
    }
    uint64_t left = f->pos < f->data.size() ? f->data.size() - f->pos : 0;
    if (*n > left) *n = left;
    std::memcpy(buf, f->data.data() + f->pos, *n);
    f->pos += *n;
    return EFI_SUCCESS;
}
EFI_STATUS EFIAPI FGetPos(EFI_FILE_PROTOCOL* p, uint64_t* pos) { need_bs("File.GetPosition"); *pos = self(p)->pos; return EFI_SUCCESS; }
EFI_STATUS EFIAPI FSetPos(EFI_FILE_PROTOCOL* p, uint64_t pos) {
    need_bs("File.SetPosition");
    File* f = self(p);
    if (f->dir) { if (pos) return EFI_UNSUPPORTED; f->pos = 0; return EFI_SUCCESS; }
    f->pos = pos == ~0ull ? f->data.size() : pos;
    return EFI_SUCCESS;
}

EFI_FILE_PROTOCOL* make_file(const std::string& path, const std::string& root) {
    auto* f = new File{};
    f->root = root;
    f->proto.Revision = 0x10000;
    f->proto.Open = FOpen;
    f->proto.Close = FClose;
    f->proto.Read = FRead;
    f->proto.GetPosition = FGetPos;
    f->proto.SetPosition = FSetPos;
    f->path = path;
    struct stat sb;
    stat(path.c_str(), &sb);
    f->dir = S_ISDIR(sb.st_mode);
    if (f->dir) {
        if (DIR* d = opendir(path.c_str())) {
            while (dirent* e = readdir(d)) f->entries.push_back(e->d_name);
            closedir(d);
        }
    } else if (FILE* fp = std::fopen(path.c_str(), "rb")) {
        f->data.resize(size_t(sb.st_size));
        if (std::fread(f->data.data(), 1, f->data.size(), fp) != f->data.size()) die("讀不了 %s", path.c_str());
        std::fclose(fp);
    }
    return &f->proto;
}

EFI_SIMPLE_FILE_SYSTEM_PROTOCOL g_fs[2]{};
EFI_STATUS EFIAPI OpenVolume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs, EFI_FILE_PROTOCOL** root) {
    need_bs("OpenVolume");
    const std::string& r = g_roots[fs - g_fs];
    *root = make_file(r, r);
    return EFI_SUCCESS;
}
EFI_LOADED_IMAGE_PROTOCOL g_li{};
int g_image_handle, g_dev[2];
int& g_device_handle = g_dev[0];
// 每顆磁碟的裝置路徑：一個 Vendor 節點（最後一個 byte 是磁碟編號）＋結束
uint8_t g_dev_dp[2][24];
std::vector<uint8_t> g_self_dp;      // 開機管理程式自己的 FilePath（檔案路徑節點＋結束）

int dev_index(EFI_HANDLE h) {
    for (int i = 0; i < 2; ++i)
        if (h == &g_dev[i] && !g_roots[i].empty()) return i;
    return -1;
}

// ---- 開機管理程式：ConIn、LocateHandleBuffer、LoadImage、StartImage ----
size_t g_key_next = 0;
EFI_STATUS EFIAPI ConInReset(EFI_SIMPLE_TEXT_INPUT_PROTOCOL*, bool) { return EFI_SUCCESS; }
EFI_STATUS EFIAPI ReadKeyStroke(EFI_SIMPLE_TEXT_INPUT_PROTOCOL*, EFI_INPUT_KEY* k) {
    need_bs("ReadKeyStroke");
    if (g_key_next >= g_keys.size()) return EFI_NOT_READY;
    const std::string& s = g_keys[g_key_next++];
    k->ScanCode = 0;
    k->UnicodeChar = 0;
    if (s == "up") k->ScanCode = 1;
    else if (s == "down") k->ScanCode = 2;
    else if (s == "enter") k->UnicodeChar = 0x0D;
    else k->UnicodeChar = CHAR16(s[0]);
    return EFI_SUCCESS;
}
EFI_SIMPLE_TEXT_INPUT_PROTOCOL g_conin{};

struct Img { int dev; std::string path; };
std::vector<Img*> g_images;

EFI_STATUS EFIAPI LocateHandleBuffer(EFI_LOCATE_SEARCH_TYPE t, const EFI_GUID* g, void*, UINTN* n, EFI_HANDLE** buf);
EFI_STATUS EFIAPI LoadImage(bool, EFI_HANDLE parent, EFI_DEVICE_PATH_PROTOCOL* dp, void* src, UINTN, EFI_HANDLE* out) {
    need_bs("LoadImage");
    if (parent != &g_image_handle) die("LoadImage 的 parent 不是開機管理程式自己");
    if (src) die("開機管理程式應該照裝置路徑載入（SourceBuffer 要是 NULL）");
    auto* p = reinterpret_cast<uint8_t*>(dp);
    int dev = -1;
    std::string path;
    for (int guard = 0; guard < 16; ++guard) {
        uint16_t len = uint16_t(p[2] | (p[3] << 8));
        if (p[0] == 0x7F && p[1] == 0xFF) break;
        if (p[0] == 1 && p[1] == 4 && len == 20) dev = p[19];
        if (p[0] == 4 && p[1] == 4) path = ascii(reinterpret_cast<const CHAR16*>(p + 4));
        p += len;
    }
    if (dev < 0 || path.empty()) die("LoadImage 的裝置路徑不完整");
    std::string host = path;
    for (char& c : host)
        if (c == '\\') c = '/';
    struct stat sb;
    if (stat((g_roots[dev] + host).c_str(), &sb) != 0) return EFI_NOT_FOUND;
    g_images.push_back(new Img{dev, path});
    *out = g_images.back();
    return EFI_SUCCESS;
}
EFI_STATUS EFIAPI StartImage(EFI_HANDLE h, UINTN*, CHAR16**) {
    need_bs("StartImage");
    auto* img = static_cast<Img*>(h);
    std::string who = "disk" + std::to_string(img->dev) + ":" + img->path;
    for (auto& f : g_fail_start)
        if (f == who) {
            std::printf("  StartImage %s → 失敗（模擬）\n", who.c_str());
            return EFI_LOAD_ERROR;
        }
    g_started = who;
    g_end = End::Started;
    std::longjmp(g_jmp, 1);
}

bool guid_is(const EFI_GUID* a, const EFI_GUID& b) { return std::memcmp(a, &b, sizeof b) == 0; }

EFI_STATUS EFIAPI HandleProtocol(EFI_HANDLE h, const EFI_GUID* g, void** out) {
    need_bs("HandleProtocol");
    if (h == &g_image_handle && guid_is(g, kLoadedImageGuid)) { *out = &g_li; return EFI_SUCCESS; }
    int d = dev_index(h);
    if (d >= 0 && guid_is(g, kSimpleFsGuid)) { *out = &g_fs[d]; return EFI_SUCCESS; }
    if (d >= 0 && guid_is(g, kDevicePathGuid)) { *out = g_dev_dp[d]; return EFI_SUCCESS; }
    return EFI_UNSUPPORTED;
}
EFI_STATUS EFIAPI LocateHandleBuffer(EFI_LOCATE_SEARCH_TYPE t, const EFI_GUID* g, void*, UINTN* n, EFI_HANDLE** buf) {
    need_bs("LocateHandleBuffer");
    if (t != ByProtocol || !guid_is(g, kSimpleFsGuid)) return EFI_NOT_FOUND;
    void* mem = nullptr;
    AllocatePool(EfiBootServicesData, 2 * sizeof(EFI_HANDLE), &mem);
    auto* hs = static_cast<EFI_HANDLE*>(mem);
    UINTN k = 0;
    // 故意把第二顆磁碟排在前面：開機管理程式要自己把開機的那顆排第一
    for (int i = 1; i >= 0; --i)
        if (!g_roots[i].empty()) hs[k++] = &g_dev[i];
    *n = k;
    *buf = hs;
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI LocateProtocol(const EFI_GUID* g, void*, void** out) {
    need_bs("LocateProtocol");
    if (guid_is(g, kGopGuid) && g_gop_w) { *out = &g_gop; return EFI_SUCCESS; }
    if (guid_is(g, kSerialIoGuid) && g_serial) { *out = &g_ser; return EFI_SUCCESS; }
    return EFI_NOT_FOUND;
}

EFI_BOOT_SERVICES g_bs{};
EFI_SYSTEM_TABLE g_st{};
EFI_CONFIGURATION_TABLE g_cfg[2];
uint8_t g_fake_rsdp[36], g_fake_dtb[64];
CHAR16 g_vendor[] = u"Zeton mock firmware";

// ---- PNG（未壓縮的 deflate stored 區塊，不需要 zlib）----
uint32_t crc_table[256];
uint32_t crc(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFF) {
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t v = i;
            for (int k = 0; k < 8; ++k) v = v & 1 ? 0xEDB88320 ^ (v >> 1) : v >> 1;
            crc_table[i] = v;
        }
    for (size_t i = 0; i < n; ++i) c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}
void be32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 3; i >= 0; --i) v.push_back(uint8_t(x >> (i * 8))); }
void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    be32(out, uint32_t(data.size()));
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    be32(out, crc(out.data() + start, out.size() - start) ^ 0xFFFFFFFF);
}
void save_png(const std::string& path) {
    std::vector<uint8_t> raw;
    for (uint32_t y = 0; y < g_gop_h; ++y) {
        raw.push_back(0);
        for (uint32_t x = 0; x < g_gop_w; ++x) {
            uint32_t p = g_fb[y * g_gop_w + x];
            uint8_t b0 = p & 0xFF, b1 = (p >> 8) & 0xFF, b2 = (p >> 16) & 0xFF;
            if (g_bgr) raw.insert(raw.end(), {b2, b1, b0}); // BGRX：位元組 B,G,R → 值 0x00RRGGBB
            else raw.insert(raw.end(), {b0, b1, b2});
        }
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    for (size_t i = 0; i < raw.size(); i += 65535) {
        size_t n = std::min<size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size());
        z.push_back(uint8_t(n)); z.push_back(uint8_t(n >> 8));
        z.push_back(uint8_t(~n)); z.push_back(uint8_t(~n >> 8));
        z.insert(z.end(), raw.begin() + long(i), raw.begin() + long(i + n));
    }
    be32(z, (b << 16) | a);
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, ihdr;
    be32(ihdr, g_gop_w); be32(ihdr, g_gop_h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) die("寫不了 %s", path.c_str());
    std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
}

std::vector<uint8_t> slurp(const std::string& p) {
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return {};
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f))) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    return d;
}

bool covered(uint64_t base, uint64_t size, zeton::MemoryType t) {
    for (uint32_t i = 0; i < g_bi->memory_region_count; ++i) {
        auto& r = g_bi->memory[i];
        if (r.type == t && r.base <= base && base + size <= r.base + r.pages * 4096) return true;
    }
    return false;
}
bool in_ranges(uint64_t base, uint64_t size) {
    for (auto& r : g_ranges)
        if (r.base <= base && base + size <= r.base + r.size) return true;
    return false;
}

struct Elf64_Ehdr_ { uint8_t ident[16]; uint16_t type, machine; uint32_t version; uint64_t entry, phoff, shoff; uint32_t flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct Elf64_Phdr_ { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; };

void check_kernel() {
    auto elf = slurp(g_esp + "/Zeton/kernel.elf");
    auto* eh = reinterpret_cast<const Elf64_Ehdr_*>(elf.data());
    uint64_t shift = g_bi->kernel_phys - (eh->entry & ~0xFFFull); // 被搬了多少
    if (g_occupied ? shift == 0 : shift != 0) die("kernel_phys %llx（位址%s被占用）", (unsigned long long)g_bi->kernel_phys, g_occupied ? "" : "沒有");
    if (shift & 0x1FFFFF) die("搬移量 %llx 不是 2 MiB 的倍數", (unsigned long long)shift);
    if (g_entry != eh->entry + shift) die("entry %llx != e_entry %llx + 搬移量", (unsigned long long)g_entry, (unsigned long long)eh->entry);
    int loads = 0;
    for (int i = 0; i < eh->phnum; ++i) {
        auto* ph = reinterpret_cast<const Elf64_Phdr_*>(elf.data() + eh->phoff + i * eh->phentsize);
        if (ph->type != 1 || !ph->memsz) continue;
        ++loads;
        auto* mem = reinterpret_cast<const uint8_t*>(ph->paddr + shift);
        if (std::memcmp(mem, elf.data() + ph->offset, ph->filesz) != 0) die("segment %d 內容不符", i);
        for (uint64_t b = ph->filesz; b < ph->memsz; ++b)
            if (mem[b]) die("segment %d 的 .bss 沒有清成 0", i);
        if (!covered(ph->paddr + shift, ph->memsz, zeton::MemoryType::KernelImage)) die("記憶體地圖沒有把 kernel segment %d 標成 KernelImage", i);
        if (!in_ranges(ph->paddr + shift, ph->memsz)) die("kernel segment %d 不在交接的 cache 範圍裡", i);
    }
    if (g_bi->version != 2) die("BootInfo 版本 %u", g_bi->version);
    uint64_t lo = ~0ull, hi = 0; // 對齊多要的頁要還乾淨
    for (int i = 0; i < eh->phnum; ++i) {
        auto* ph = reinterpret_cast<const Elf64_Phdr_*>(elf.data() + eh->phoff + i * eh->phentsize);
        if (ph->type != 1 || !ph->memsz) continue;
        lo = std::min<uint64_t>(lo, ph->paddr + shift);
        hi = std::max<uint64_t>(hi, (ph->paddr + shift + ph->memsz + 4095) & ~4095ull);
    }
    uint64_t kernel_pages = 0;
    for (auto& al : g_allocs)
        if (al.type == EfiLoaderCode) kernel_pages += al.pages;
    if (kernel_pages != (hi - lo) / 4096) die("kernel 占 %llu 頁，留下的 EfiLoaderCode 有 %llu 頁", (unsigned long long)(hi - lo) / 4096, (unsigned long long)kernel_pages);
    uint64_t marked = 0; // loader 自己的程式要還回去：標成 KernelImage 的剛好是核心那一段
    for (uint32_t i = 0; i < g_bi->memory_region_count; ++i) if (g_bi->memory[i].type == zeton::MemoryType::KernelImage) marked += g_bi->memory[i].pages;
    if (marked != kernel_pages) die("核心占 %llu 頁，標成 KernelImage 的有 %llu 頁", (unsigned long long)kernel_pages, (unsigned long long)marked);
    if (!covered(0x7E00000, 0x2B000, zeton::MemoryType::BootloaderReclaim)) die("loader 自己的程式沒有標成 BootloaderReclaim");
    // 韌體表格是空的：x86 用 COM1 慣例位址、RISC-V 退到 SBI、ARM 沒有主控台
    static const zeton::ConsoleKind want[] = {zeton::ConsoleKind::Pc16550, zeton::ConsoleKind::None, zeton::ConsoleKind::Sbi};
    if (g_bi->platform.console != want[ZETON_LOADER_ARCH]) die("主控台種類 %u", unsigned(g_bi->platform.console));
    std::printf("  kernel: %d PT_LOAD 內容正確，entry 0x%llx\n", loads, (unsigned long long)g_entry);
}

void check_modules() {
    std::vector<std::string> want;
    if (DIR* d = opendir((g_esp + "/Zeton/modules").c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.size() > 6 && n.substr(n.size() - 6) == ".scxml") want.push_back(n);
        }
        closedir(d);
    }
    if (DIR* d = opendir((g_esp + "/Zeton/services").c_str())) { // 使用者空間的服務：名稱帶著 services/
        while (dirent* e = readdir(d)) if (e->d_name[0] != '.') want.push_back(std::string("services/") + e->d_name);
        closedir(d);
    }
    const size_t loose = want.size();
    for (const char* f : {"kernel.statemap", "z-init.elf", "services.xml"}) want.push_back(f);
    if (g_bi->boot_module_count != want.size()) die("開機模組 %u 個，應該 %zu 個", g_bi->boot_module_count, want.size());
    for (size_t w = 0; w < want.size(); ++w) {
        const std::string& n = want[w];
        const zeton::BootModule* m = nullptr;
        for (uint32_t i = 0; i < g_bi->boot_module_count; ++i)
            if (n == zeton::boot_module(*g_bi, i).name) m = &zeton::boot_module(*g_bi, i);
        if (!m) die("少了模組 %s", n.c_str());
        auto bytes = slurp(g_esp + (w >= loose || n.rfind("services/", 0) == 0 ? "/Zeton/" : "/Zeton/modules/") + n);
        if (m->size != bytes.size() || std::memcmp(reinterpret_cast<void*>(m->base), bytes.data(), bytes.size()) != 0)
            die("模組 %s 內容不符", n.c_str());
        if (!covered(m->base, m->size, zeton::MemoryType::BootModules)) die("模組 %s 在記憶體地圖上不是 BootModules", n.c_str());
        if (!in_ranges(m->base, m->size)) die("模組 %s 不在交接的 cache 範圍裡", n.c_str());
    }
    uint64_t bi = reinterpret_cast<uint64_t>(g_bi);
    if (!covered(bi, sizeof(zeton::BootInfo), zeton::MemoryType::BootModules)) die("BootInfo 在記憶體地圖上不是 BootModules");
    if (!in_ranges(bi, sizeof(zeton::BootInfo))) die("BootInfo 不在交接的 cache 範圍裡");
    std::printf("  modules: %u 個（含 kernel.statemap、z-init.elf、services.xml、services/）內容正確\n", g_bi->boot_module_count);
}

} // namespace

extern "C" uint64_t zeton_loader_clock_hz(EFI_BOOT_SERVICES*, uint32_t, const char**) { return ZETON_LOADER_ARCH == 2 ? 0 : 1234567890; }

extern "C" [[noreturn]] void zeton_loader_handoff(uint64_t entry, zeton::BootInfo* bi, const uefi::Range* r, uint32_t n) {
    if (!g_exited) die("還沒 ExitBootServices 就交接");
    g_entry = entry;
    g_bi = bi;
    g_ranges.assign(r, r + n);
    g_end = End::Handoff;
    std::longjmp(g_jmp, 1);
}

int main(int argc, char** argv) {
    std::string scenario = "boot", png, expect_fail, expect_start;
    std::vector<std::string> expect_log, reject_log;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&] { if (i + 1 >= argc) die("%s 少了參數", a.c_str()); return std::string(argv[++i]); };
        if (a == "--esp") g_esp = next();
        else if (a == "--esp2") g_esp2 = next();
        else if (a == "--keys") {
            std::string v = next();
            for (size_t i = 0; i <= v.size();) {
                size_t j = v.find(',', i);
                if (j == std::string::npos) j = v.size();
                g_keys.push_back(v.substr(i, j - i));
                i = j + 1;
            }
        } else if (a == "--fail-start") g_fail_start.push_back(next());
        else if (a == "--self") {
            std::string v = next();
            std::vector<uint16_t> w(v.begin(), v.end());
            w.push_back(0);
            size_t len = 4 + w.size() * 2;
            g_self_dp.assign(len + 4, 0);
            g_self_dp[0] = 4; g_self_dp[1] = 4; g_self_dp[2] = uint8_t(len); g_self_dp[3] = uint8_t(len >> 8);
            std::memcpy(g_self_dp.data() + 4, w.data(), w.size() * 2);
            g_self_dp[len] = 0x7F; g_self_dp[len + 1] = 0xFF; g_self_dp[len + 2] = 4;
        } else if (a == "--expect-start") expect_start = next();
        else if (a == "--scenario") scenario = next();
        else if (a == "--png") png = next();
        else if (a == "--gop") {
            std::string v = next();
            if (v == "none") g_gop_w = g_gop_h = 0;
            else if (std::sscanf(v.c_str(), "%ux%u", &g_gop_w, &g_gop_h) != 2) die("--gop WxH");
        } else if (a == "--rgb") g_bgr = false;
        else if (a == "--occupy") g_occupied = true;
        else if (a == "--no-serial") g_serial = false;
        else if (a == "--ebs-fail") g_ebs_fail = std::atoi(next().c_str());
        else if (a == "--expect-fail") expect_fail = next();
        else if (a == "--expect-log") expect_log.push_back(next());
        else if (a == "--reject-log") reject_log.push_back(next());
        else die("不認得的參數 %s", a.c_str());
    }
    if (g_esp.empty()) die("要 --esp");

    g_con.OutputString = OutputString;
    g_con.ClearScreen = ClearScreen;
    g_con.EnableCursor = EnableCursor;
    g_ser.Write = SerialWrite;
    g_bs.AllocatePages = AllocatePages;
    g_bs.FreePages = FreePages;
    g_bs.GetMemoryMap = GetMemoryMap;
    g_bs.AllocatePool = AllocatePool;
    g_bs.FreePool = FreePool;
    g_bs.HandleProtocol = HandleProtocol;
    g_bs.ExitBootServices = ExitBootServices;
    g_bs.Stall = Stall;
    g_bs.SetWatchdogTimer = SetWatchdogTimer;
    g_bs.LocateProtocol = LocateProtocol;
    g_roots[0] = g_esp;
    g_roots[1] = g_esp2;
    for (int i = 0; i < 2; ++i) {
        g_fs[i].OpenVolume = OpenVolume;
        uint8_t* d = g_dev_dp[i];
        d[0] = 1; d[1] = 4; d[2] = 20; d[19] = uint8_t(i);
        d[20] = 0x7F; d[21] = 0xFF; d[22] = 4;
    }
    g_li.DeviceHandle = &g_device_handle;
    if (!g_self_dp.empty()) g_li.FilePath = g_self_dp.data();
    g_conin.Reset = ConInReset;
    g_conin.ReadKeyStroke = ReadKeyStroke;
    g_st.ConIn = &g_conin;
    g_bs.LoadImage = LoadImage;
    g_bs.StartImage = StartImage;
    g_bs.LocateHandleBuffer = LocateHandleBuffer;
    std::memcpy(g_fake_rsdp, "RSD PTR ", 8);
    g_cfg[0] = {kAcpi20TableGuid, g_fake_rsdp};
    g_cfg[1] = {kDtbTableGuid, g_fake_dtb};
    g_st.FirmwareVendor = g_vendor;
    g_st.FirmwareRevision = 0x10000;
    g_st.ConOut = &g_con;
    g_st.BootServices = &g_bs;
    g_st.NumberOfTableEntries = 2;
    g_st.ConfigurationTable = g_cfg;
    if (g_gop_w) {
        g_fb.assign(size_t(g_gop_w) * g_gop_h, 0x00FF00FF); // 洋紅：沒畫到的地方一眼看得出來
        g_mode_info.HorizontalResolution = g_gop_w;
        g_mode_info.VerticalResolution = g_gop_h;
        g_mode_info.PixelsPerScanLine = g_gop_w;
        g_mode_info.PixelFormat = g_bgr ? PixelBlueGreenRedReserved8BitPerColor : PixelRedGreenBlueReserved8BitPerColor;
        g_mode.Info = &g_mode_info;
        g_mode.FrameBufferBase = reinterpret_cast<uint64_t>(g_fb.data());
        g_mode.FrameBufferSize = g_fb.size() * 4;
        g_gop.Mode = &g_mode;
    }

    if (g_occupied) { // kernel 映像中間有一頁已經被占用（不在 g_allocs：韌體自己的）
        auto elf = slurp(g_esp + "/Zeton/kernel.elf");
        void* at = reinterpret_cast<void*>((reinterpret_cast<const Elf64_Ehdr_*>(elf.data())->entry & ~0xFFFull) + 0x100000);
        if (mmap(at, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != at) die("--occupy：占不到 %p", at);
    }

    if (setjmp(g_jmp) == 0) {
        efi_main(&g_image_handle, &g_st);
        die("efi_main 回來了");
    }
    if (!png.empty() && g_gop_w) save_png(png);
    std::string all = g_conout + g_serial_out;

    std::printf("[%s] %s，ExitBootServices 呼叫 %d 次\n", scenario.c_str(),
                g_end == End::Handoff ? "交接給 kernel" : g_end == End::Started ? ("StartImage " + g_started).c_str() : "停機", g_ebs_calls);
    for (auto& s : expect_log)
        if (all.find(s) == std::string::npos) die("日誌裡沒有「%s」", s.c_str());
    for (auto& s : reject_log)
        if (all.find(s) != std::string::npos) die("日誌裡不該有「%s」", s.c_str());

    if (!expect_fail.empty()) {
        if (g_end != End::Halt) die("應該失敗（%s），卻沒有停機", expect_fail.c_str());
        if (all.find(expect_fail) == std::string::npos) die("失敗原因不是 %s", expect_fail.c_str());
        if (all.find("BOOT FAILED") == std::string::npos) die("沒有印出 BOOT FAILED");
        std::printf("  如預期失敗：%s\n", expect_fail.c_str());
        return 0;
    }
#if defined(ZETON_TEST_BOOTMGR)
    if (g_end != End::Started) die("開機管理程式沒有開任何東西");
    if (!expect_start.empty() && g_started != expect_start) die("開的是 %s，應該是 %s", g_started.c_str(), expect_start.c_str());
    if (all.find("BOOT FAILED") != std::string::npos) die("不該失敗");
    if (g_gop_w) for (uint32_t p : g_fb) if (p == 0x00FF00FF) die("framebuffer 有沒畫到的像素");
    std::printf("  選單等了 %.2f 秒\n", double(g_fake_us) / 1e6);
    return 0;
#else
    if (g_end != End::Handoff) die("沒有交接給 kernel");
    if (g_bi->magic != zeton::kBootInfoMagic || g_bi->version != zeton::kBootInfoVersion) die("BootInfo magic/version 錯");
    if (g_bi->arch != uefi::kArchId) die("BootInfo.arch = %u", g_bi->arch);
    if (g_bi->acpi_rsdp != reinterpret_cast<uint64_t>(g_fake_rsdp)) die("ACPI RSDP 沒填");
    if (g_gop_w) {
        auto& fb = g_bi->framebuffer;
        if (fb.base != g_mode.FrameBufferBase || fb.width != g_gop_w || fb.height != g_gop_h || fb.pixels_per_line != g_gop_w ||
            fb.format != (g_bgr ? zeton::PixelFormat::BGRX8 : zeton::PixelFormat::RGBX8))
            die("BootInfo.framebuffer 不對");
        // 圖形畫面之後 ConOut 不能再有字（會蓋在畫面上）
        if (g_conout.find("kernel.elf") != std::string::npos) die("圖形模式時還寫 ConOut");
        if (g_serial && g_serial_out.find("kernel.elf:") == std::string::npos) die("圖形模式時序列埠沒有日誌");
        for (uint32_t p : g_fb)
            if (p == 0x00FF00FF) die("framebuffer 有沒畫到的像素");
    } else if (g_conout.find("kernel.elf:") == std::string::npos) {
        die("文字模式時 ConOut 沒有日誌");
    }
    check_kernel();
    check_modules();
    std::printf("  記憶體地圖 %u 區（合併後）\n", g_bi->memory_region_count);
    return 0;
#endif
}
