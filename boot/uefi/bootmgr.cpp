// Zeton 開機管理程式（\EFI\Zeton\bootmgr.efi；OpenDuet 機器上放在 \EFI\OC\OpenCore.efi，由 DUET 的 BDS 開）
//
// 流程由 SCXML 驅動（boot/scxml/bootmgr.scxml 內嵌；ESP 上有 \EFI\Zeton\bootmgr.scxml 時改用那一份）：
//
//   banner → graphics → scan → menu → start ──(error.*)──→ menu（剛剛失敗的那一項標成失敗）
//                          └─ error.none（找不到可開的系統，或全部失敗）→ failed
//
//   scan   在每個有檔案系統的分割區找：Zeton（\EFI\BOOT\BOOT<ARCH>.EFI ＋ \Zeton\kernel.elf）、
//          Windows（\EFI\Microsoft\Boot\bootmgfw.efi）、Linux（\EFI\<名稱>\shim<arch>.efi 或 grub<arch>.efi）、
//          其他 \EFI\BOOT\BOOT<ARCH>.EFI
//   menu   開機畫面上列出來（文字模式就印在主控台）：方向鍵、數字鍵選，Enter 開機；
//          沒人按鍵就倒數 3 秒，開第一個沒失敗的（失敗回來後也一樣，所以沒人在旁邊時會一個一個試下去）
//   start  LoadImage（照 裝置路徑＋檔案路徑）→ StartImage。開起來的程式回來（失敗或結束）→ error.start
#include <zeton/state_action.h>
#include "loader.h"
#include <zeton/scxml/chart.h>

#include "bootmgr_scxml.inc" // kEmbeddedBootmgrScxml（CMake 由 boot/scxml/bootmgr.scxml 產生）

namespace loader {

namespace {

#if ZETON_LOADER_ARCH == 0
const CHAR16* const kBootName = u"BOOTX64.EFI";
const CHAR16* const kSuffix = u"x64";
#elif ZETON_LOADER_ARCH == 1
const CHAR16* const kBootName = u"BOOTAA64.EFI";
const CHAR16* const kSuffix = u"aa64";
#else
const CHAR16* const kBootName = u"BOOTRISCV64.EFI";
const CHAR16* const kSuffix = u"riscv64";
#endif

constexpr int kMaxEntries = 12;
constexpr int kTimeoutSeconds = 3;

struct Entry {
    char name[48];
    CHAR16 path[96];
    EFI_HANDLE device;
    bool failed;
};

struct Ctx {
    EFI_SYSTEM_TABLE* st = nullptr;
    EFI_BOOT_SERVICES* bs = nullptr;
    EFI_HANDLE image = nullptr;
    EFI_LOADED_IMAGE_PROTOCOL* li = nullptr;
    const CHAR16* self_path = nullptr; // 自己的檔案路徑（不要把自己列進選單）
    Entry e[kMaxEntries];
    int n = 0;
    int sel = 0;
    bool user = false; // 按過鍵：之後不再自動倒數（沒人按鍵時，失敗後會倒數開下一個）
    Line why;
};
Ctx C;

// ---------- 字串 ----------
size_t wlen(const CHAR16* s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}
CHAR16 lower(CHAR16 c) { return c >= u'A' && c <= u'Z' ? CHAR16(c - u'A' + u'a') : c; }
bool wieq(const CHAR16* a, const CHAR16* b) {
    while (*a && lower(*a) == lower(*b)) ++a, ++b;
    return lower(*a) == lower(*b);
}
void wcat(CHAR16* d, size_t cap, const CHAR16* s) {
    size_t n = wlen(d);
    while (*s && n + 1 < cap) d[n++] = *s++;
    d[n] = 0;
}
void wset(CHAR16* d, size_t cap, const CHAR16* s) {
    d[0] = 0;
    wcat(d, cap, s);
}
void ascii(char* d, size_t cap, const char* s) {
    size_t n = 0;
    while (*s && n + 1 < cap) d[n++] = *s++;
    d[n] = 0;
}

// ---------- 檔案 ----------
bool exists(EFI_FILE_PROTOCOL* root, const CHAR16* path) {
    EFI_FILE_PROTOCOL* f = nullptr;
    if (EFI_ERROR(root->Open(root, &f, path, EFI_FILE_MODE_READ, 0)) || !f) return false;
    f->Close(f);
    return true;
}

bool is_self(EFI_HANDLE dev, const CHAR16* path) {
    return C.li && dev == C.li->DeviceHandle && C.self_path && wieq(C.self_path, path);
}

void add(EFI_HANDLE dev, const char* name, const CHAR16* path, const char* tag = nullptr) {
    if (C.n >= kMaxEntries || is_self(dev, path)) return;
    for (int i = 0; i < C.n; ++i)
        if (C.e[i].device == dev && wieq(C.e[i].path, path)) return;
    Entry& e = C.e[C.n++];
    Line l;
    l.s(name);
    if (tag) l.s(" (").s(tag).c(')');
    ascii(e.name, sizeof(e.name), l.text());
    wset(e.path, 96, path);
    e.device = dev;
    e.failed = false;
}

// LoadedImage 的 FilePath：找到檔案路徑節點（Media／4）就取出字串
const CHAR16* file_path_of(void* dp) {
    auto* p = static_cast<uint8_t*>(dp);
    for (int guard = 0; p && guard < 32; ++guard) {
        uint16_t len = uint16_t(p[2] | (p[3] << 8));
        if (p[0] == 0x7F || len < 4) return nullptr;
        if (p[0] == 4 && p[1] == 4) return reinterpret_cast<const CHAR16*>(p + 4);
        p += len;
    }
    return nullptr;
}

void scan_volume(EFI_HANDLE dev, int index) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs = nullptr;
    if (EFI_ERROR(C.bs->HandleProtocol(dev, &kSimpleFsGuid, reinterpret_cast<void**>(&fs))) || !fs) return;
    EFI_FILE_PROTOCOL* root = nullptr;
    if (EFI_ERROR(fs->OpenVolume(fs, &root)) || !root) return;
    char vol[8] = {'d', 'i', 's', 'k', ' ', char('0' + index % 10), 0};
    const char* tag = index ? vol : nullptr;

    CHAR16 boot[48] = u"\\EFI\\BOOT\\";
    wcat(boot, 48, kBootName);
    bool zeton = exists(root, boot) && exists(root, u"\\Zeton\\kernel.elf");
    if (zeton) add(dev, "Zeton", boot, tag);
    if (exists(root, u"\\EFI\\Microsoft\\Boot\\bootmgfw.efi")) add(dev, "Windows", u"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", tag);

    // \EFI\<名稱>\shim<arch>.efi／grub<arch>.efi（Linux 發行版）
    EFI_FILE_PROTOCOL* efi = nullptr;
    if (!EFI_ERROR(root->Open(root, &efi, u"\\EFI", EFI_FILE_MODE_READ, 0)) && efi) {
        alignas(8) uint8_t buf[512];
        for (int guard = 0; guard < 64; ++guard) {
            UINTN n = sizeof(buf);
            if (EFI_ERROR(efi->Read(efi, &n, buf)) || n == 0) break;
            uint64_t attr = *reinterpret_cast<uint64_t*>(buf + 72);
            auto* dname = reinterpret_cast<const CHAR16*>(buf + 80);
            if (!(attr & 0x10) || dname[0] == u'.' || wieq(dname, u"BOOT") || wieq(dname, u"Microsoft") ||
                wieq(dname, u"OC") || wieq(dname, u"Zeton"))
                continue;
            static const CHAR16* const kStems[] = {u"shim", u"grub"};
            for (const CHAR16* stem : kStems) {
                CHAR16 p[96] = u"\\EFI\\";
                wcat(p, 96, dname);
                wcat(p, 96, u"\\");
                wcat(p, 96, stem);
                wcat(p, 96, kSuffix);
                wcat(p, 96, u".efi");
                if (exists(root, p)) {
                    Line name;
                    name.s("Linux ").w(dname);
                    add(dev, name.text(), p, tag);
                    break;
                }
            }
        }
        efi->Close(efi);
    }
    if (!zeton && exists(root, boot)) {
        Line name;
        name.w(kBootName);
        add(dev, name.text(), boot, tag);
    }
    root->Close(root);
}

// ---------- 動作 ----------
const char* bootmgr_banner() {
    log().s("Zeton Boot Manager ").s(kVersion).s(" (").s(kArchName).s(")  J.A.R.V.I.S").end();
    log().s("firmware: ").w(C.st->FirmwareVendor).s(" rev ").hex(C.st->FirmwareRevision).end();
    return "done";
}

Framebuffer g_fb{};

const char* bootmgr_graphics() {
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = nullptr;
    if (EFI_ERROR(C.bs->LocateProtocol(&kGopGuid, nullptr, reinterpret_cast<void**>(&gop))) || !gop || !gop->Mode ||
        !gop->Mode->Info) {
        log().s("GOP: not available, text console only").end();
        return "error.gop";
    }
    auto* info = gop->Mode->Info;
    g_fb.base = gop->Mode->FrameBufferBase;
    g_fb.size = gop->Mode->FrameBufferSize;
    g_fb.width = info->HorizontalResolution;
    g_fb.height = info->VerticalResolution;
    g_fb.pixels_per_line = info->PixelsPerScanLine;
    g_fb.format = info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor   ? PixelFormat::RGBX8
                  : info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ? PixelFormat::BGRX8
                                                                               : PixelFormat::Other;
    if (g_fb.format == PixelFormat::Other || g_fb.base == 0) return "error.gop";
    return "done";
}

const char* bootmgr_scan() {
    C.n = 0;
    EFI_HANDLE* handles = nullptr;
    UINTN count = 0;
    if (!EFI_ERROR(C.bs->LocateHandleBuffer(ByProtocol, &kSimpleFsGuid, nullptr, &count, &handles)) && handles) {
        // 自己所在的磁碟先掃，Zeton 排在最前面
        if (C.li) scan_volume(C.li->DeviceHandle, 0);
        int idx = 1;
        for (UINTN i = 0; i < count; ++i)
            if (!C.li || handles[i] != C.li->DeviceHandle) scan_volume(handles[i], idx++);
        C.bs->FreePool(handles);
    } else if (C.li) {
        scan_volume(C.li->DeviceHandle, 0);
    }
    for (int i = 0; i < C.n; ++i) log().dec(uint64_t(i + 1)).s(". ").s(C.e[i].name).s("  ").w(C.e[i].path).end();
    if (!C.n) {
        C.why.s("no bootable operating system found");
        return "error.none";
    }
    log().dec(uint64_t(C.n)).s(" boot option(s)").end();
    return "done";
}

void draw_menu(int seconds) {
    const char* items[kMaxEntries];
    char marked[kMaxEntries][56];
    for (int i = 0; i < C.n; ++i) {
        Line l;
        l.s(C.e[i].name);
        if (C.e[i].failed) l.s("  [failed]");
        ascii(marked[i], sizeof(marked[i]), l.text());
        items[i] = marked[i];
    }
    Line hint;
    hint.s("Enter: boot   Up/Down or 1-9: select");
    if (seconds > 0) hint.s("   auto in ").dec(uint64_t(seconds)).s(" s");
    if (splash::active()) splash::menu(items, C.n, C.sel, hint.text());
}

int first_ok() {
    for (int i = 0; i < C.n; ++i)
        if (!C.e[i].failed) return i;
    return -1;
}

const char* bootmgr_menu() {
    if (first_ok() < 0) {
        C.why.s("every boot option failed");
        return "error.none";
    }
    if (C.e[C.sel].failed) C.sel = first_ok();
    int seconds = C.user ? 0 : kTimeoutSeconds;
    if (!splash::active())
        for (int i = 0; i < C.n; ++i)
            log().s(i == C.sel ? "> " : "  ").dec(uint64_t(i + 1)).s(". ").s(C.e[i].name).s(C.e[i].failed ? "  [failed]" : "").end();
    draw_menu(seconds);

    // 倒數時每 50 ms 看一次鍵盤；按了任何鍵就停止倒數，等 Enter
    int ticks = seconds * 20;
    bool counting = seconds > 0;
    for (int guard = 0; guard < 20 * 60 * 60; ++guard) {
        EFI_INPUT_KEY key{};
        EFI_STATUS s = C.st->ConIn ? C.st->ConIn->ReadKeyStroke(C.st->ConIn, &key) : EFI_NOT_READY;
        if (!EFI_ERROR(s)) {
            counting = false;
            C.user = true;
            int was = C.sel;
            if (key.UnicodeChar == 0x0D) break;
            if (key.ScanCode == 1 && C.sel > 0) --C.sel;                 // 上
            if (key.ScanCode == 2 && C.sel + 1 < C.n) ++C.sel;           // 下
            if (key.UnicodeChar >= u'1' && key.UnicodeChar <= u'9' && key.UnicodeChar - u'1' < C.n) {
                C.sel = key.UnicodeChar - u'1';
                break;
            }
            if (was != C.sel) draw_menu(0);
            continue;
        }
        if (counting) {
            if (ticks % 20 == 0) draw_menu(ticks / 20);
            if (ticks-- <= 0) break;
        } else if (!C.st->ConIn) {
            break; // 沒有鍵盤：直接開
        }
        C.bs->Stall(50000);
    }
    log().s("boot: ").s(C.e[C.sel].name).end();
    return "done";
}

// 裝置路徑 ＋ 檔案路徑節點 ＋ 結束節點
EFI_DEVICE_PATH_PROTOCOL* file_device_path(EFI_HANDLE dev, const CHAR16* path) {
    uint8_t* devdp = nullptr;
    C.bs->HandleProtocol(dev, &kDevicePathGuid, reinterpret_cast<void**>(&devdp));
    size_t devlen = 0;
    for (uint8_t* p = devdp; p;) {
        uint16_t len = uint16_t(p[2] | (p[3] << 8));
        if (p[0] == 0x7F && p[1] == 0xFF) break;
        if (len < 4) break;
        devlen += len;
        p += len;
    }
    size_t plen = (wlen(path) + 1) * 2, flen = 4 + plen, total = devlen + flen + 4;
    uint8_t* out = nullptr;
    if (EFI_ERROR(C.bs->AllocatePool(EfiLoaderData, total, reinterpret_cast<void**>(&out)))) return nullptr;
    for (size_t i = 0; i < devlen; ++i) out[i] = devdp[i];
    uint8_t* f = out + devlen;
    f[0] = 4;
    f[1] = 4;
    f[2] = uint8_t(flen);
    f[3] = uint8_t(flen >> 8);
    const auto* src = reinterpret_cast<const uint8_t*>(path);
    for (size_t i = 0; i < plen; ++i) f[4 + i] = src[i];
    uint8_t* end = f + flen;
    end[0] = 0x7F;
    end[1] = 0xFF;
    end[2] = 4;
    end[3] = 0;
    return reinterpret_cast<EFI_DEVICE_PATH_PROTOCOL*>(out);
}

const char* bootmgr_start() {
    Entry& e = C.e[C.sel];
    EFI_DEVICE_PATH_PROTOCOL* dp = file_device_path(e.device, e.path);
    EFI_HANDLE h = nullptr;
    EFI_STATUS s = dp ? C.bs->LoadImage(false, C.image, dp, nullptr, 0, &h) : EFI_OUT_OF_RESOURCES;
    if (dp) C.bs->FreePool(dp);
    if (EFI_ERROR(s) || !h) {
        e.failed = true;
        log().s("LoadImage ").w(e.path).s(" failed ").hex(s).end();
        return "error.load";
    }
    log().s("StartImage ").w(e.path).end();
    UINTN exit_size = 0;
    CHAR16* exit_data = nullptr;
    s = C.bs->StartImage(h, &exit_size, &exit_data);
    // 回來了：程式失敗或自己結束。回選單（這一項標成失敗）
    e.failed = true;
    log().w(e.path).s(" returned ").hex(s).end();
    return "error.start";
}

struct Action {
    const char* state;
    const char* (*run)();
};
// 名稱照 zeton/state_action.h 的規則；圖上沒有的，建置時會擋下來
#define ACTIONS(X) X(banner) X(graphics) X(scan) X(menu) X(start)
#define ROW(st) {#st, bootmgr_##st},
const Action kActions[] = {ACTIONS(ROW)};
ZT_STATE_LIST(bootmgr, ACTIONS)

// ---------- 狀態圖 ----------
scxml::Chart* g_chart = nullptr;
const char* g_entered = nullptr;

void hook_enter(void*, int, const char* id) {
    for (int i = 1; i < g_chart->state_count(); ++i)
        if (g_chart->is_atomic(i) && str_eq(g_chart->state_id(i), id)) g_entered = g_chart->state_id(i);
}
void hook_log(void*, int, const char* label, const char* expr) {
    Line l = log();
    l.s("[bootmgr.scxml] ");
    if (label) l.s(label).s(expr ? ": " : "");
    if (expr) l.s(expr);
    l.end();
}

bool load_chart(const char* text, size_t len, scxml::Arena& arena, const char** err) {
    static const scxml::Hooks hooks = {nullptr, nullptr, hook_enter, nullptr, hook_log};
    size_t mark = arena.used;
    g_chart = scxml::Chart::create(arena);
    if (g_chart && g_chart->load(text, len, arena, 0, hooks, err)) return true;
    if (!g_chart) *err = "out of memory";
    arena.used = mark;
    return false;
}

[[noreturn]] void halt(const char* why) {
    log().s("BOOT FAILED: ").s(why).end();
    splash::fail(why);
    log().s("system halted").end();
    for (;;) C.bs->Stall(1000000);
}

EFI_STATUS read_all(EFI_FILE_PROTOCOL* root, const CHAR16* path, uint8_t*& data, UINTN& size) {
    EFI_FILE_PROTOCOL* f = nullptr;
    if (!root || EFI_ERROR(root->Open(root, &f, path, EFI_FILE_MODE_READ, 0)) || !f) return EFI_NOT_FOUND;
    uint64_t sz = 0;
    f->SetPosition(f, ~0ull);
    f->GetPosition(f, &sz);
    f->SetPosition(f, 0);
    EFI_STATUS s = C.bs->AllocatePool(EfiLoaderData, sz + 1, reinterpret_cast<void**>(&data));
    if (!EFI_ERROR(s)) {
        size = sz;
        s = f->Read(f, &size, data);
    }
    f->Close(f);
    return s;
}

} // namespace

extern "C" EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE* st) {
    C.image = image;
    C.st = st;
    C.bs = st->BootServices;
    C.bs->SetWatchdogTimer(0, 0, 0, nullptr);
    log_init(st);
    st->ConOut->ClearScreen(st->ConOut);
    if (st->ConIn) st->ConIn->Reset(st->ConIn, false);
    C.bs->HandleProtocol(image, &kLoadedImageGuid, reinterpret_cast<void**>(&C.li));
    if (C.li) C.self_path = file_path_of(C.li->FilePath);

    constexpr UINTN kArenaSize = 128 * 1024;
    void* arena_mem = nullptr;
    if (EFI_ERROR(C.bs->AllocatePool(EfiLoaderData, kArenaSize, &arena_mem))) halt("AllocatePool(SCXML arena)");
    scxml::Arena arena{static_cast<uint8_t*>(arena_mem), kArenaSize, 0};

    // ESP 上的 \EFI\Zeton\bootmgr.scxml 優先
    const char* err = nullptr;
    bool loaded = false;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs = nullptr;
    EFI_FILE_PROTOCOL* root = nullptr;
    if (C.li && !EFI_ERROR(C.bs->HandleProtocol(C.li->DeviceHandle, &kSimpleFsGuid, reinterpret_cast<void**>(&fs))) && fs)
        fs->OpenVolume(fs, &root);
    uint8_t* ov = nullptr;
    UINTN ov_size = 0;
    if (!EFI_ERROR(read_all(root, u"\\EFI\\Zeton\\bootmgr.scxml", ov, ov_size))) {
        loaded = load_chart(reinterpret_cast<const char*>(ov), ov_size, arena, &err);
        if (loaded) log().s("flow: \\EFI\\Zeton\\bootmgr.scxml from ESP").end();
        else log().s("flow: \\EFI\\Zeton\\bootmgr.scxml rejected (").s(err ? err : "?").s("), using built-in").end();
    }
    if (root) root->Close(root);
    if (!loaded && !load_chart(reinterpret_cast<const char*>(kEmbeddedBootmgrScxml), sizeof(kEmbeddedBootmgrScxml) - 1, arena, &err))
        halt(err ? err : "built-in bootmgr.scxml");

    Line footer;
    footer.s("Zeton Boot Manager ").s(kVersion).s(" - ").s(kArchName);
    const char* last_state = "";
    const char* last_event = "";

    g_chart->start();
    for (int step = 0; step < 256; ++step) {
        const char* state = g_entered;
        g_entered = nullptr;
        if (!state) {
            C.why.s("bootmgr.scxml has no transition for '").s(last_event).s("' in state '").s(last_state).c('\'');
            halt(C.why.text());
        }
        if (state[0] == 'f' && state[1] == 'a' && state[2] == 'i' && state[3] == 'l') halt(C.why.text()[0] ? C.why.text() : "boot failed");
        if (!g_chart->running()) halt("bootmgr.scxml finished without starting an operating system");

        const char* event = "done";
        bool found = false;
        for (const Action& a : kActions)
            if (str_eq(a.state, state)) {
                event = a.run();
                found = true;
                break;
            }
        if (!found) log().s("[bootmgr.scxml] ").s(state).s(": no built-in action, done").end();
        if (found && str_eq(state, "graphics") && str_eq(event, "done") && !splash::active()) {
            if (splash::init(g_fb)) {
                log_use_conout(false);
                if (st->ConOut->EnableCursor) st->ConOut->EnableCursor(st->ConOut, false);
                splash::draw(0, footer.text());
                log().s("Zeton Boot Manager ").s(kVersion).s(" (").s(kArchName).s(") - graphics ").dec(g_fb.width).c('x').dec(g_fb.height).end();
            } else {
                event = "error.gop";
            }
        }
        last_state = state;
        last_event = event;
        g_chart->send(event);
    }
    halt("bootmgr.scxml did not settle within 256 steps");
}

} // namespace loader
