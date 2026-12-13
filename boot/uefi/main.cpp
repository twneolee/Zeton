// NovaOS UEFI Loader
//
// 流程：
//   1. 顯示開機橫幅
//   2. 取得 GOP framebuffer、ACPI RSDP
//   3. 從 ESP 載入 \NovaOS\kernel.elf（ELF64，依 p_paddr 放置）
//   4. 載入 \NovaOS\modules\*.scxml 作為開機模組（每個模組的狀態圖），以及 \NovaOS\kernel.statemap（state ↔ 位址）
//   5. 取得記憶體地圖 → ExitBootServices → 跳入 kernel（SysV ABI，rdi = BootInfo*）
//
// 之後計畫：loader 本身的流程也改由 boot/scxml/loader.scxml 驅動。

#include "efi.h"
#include "elf64.h"
#include <nova/boot_info.h>

using namespace nova;

namespace {

EFI_SYSTEM_TABLE* gST = nullptr;
EFI_BOOT_SERVICES* gBS = nullptr;
EFI_HANDLE gImage = nullptr;

// ---------- 小工具 ----------
void print(const CHAR16* s) { gST->ConOut->OutputString(gST->ConOut, s); }

void printHex(uint64_t v) {
    CHAR16 buf[19];
    buf[0] = u'0';
    buf[1] = u'x';
    for (int i = 0; i < 16; ++i) {
        uint8_t n = (v >> ((15 - i) * 4)) & 0xF;
        buf[2 + i] = n < 10 ? CHAR16(u'0' + n) : CHAR16(u'A' + n - 10);
    }
    buf[18] = 0;
    print(buf);
}

void printDec(uint64_t v) {
    CHAR16 buf[21];
    int i = 20;
    buf[i] = 0;
    do { buf[--i] = CHAR16(u'0' + v % 10); v /= 10; } while (v && i > 0);
    print(&buf[i]);
}

[[noreturn]] void halt(const CHAR16* why, EFI_STATUS st) {
    print(u"\r\n[NovaOS] BOOT FAILED: ");
    print(why);
    print(u" status=");
    printHex(st);
    print(u"\r\n");
    for (;;) gBS->Stall(1000000);
}

bool guidEq(const EFI_GUID& a, const EFI_GUID& b) {
    const uint8_t* x = reinterpret_cast<const uint8_t*>(&a);
    const uint8_t* y = reinterpret_cast<const uint8_t*>(&b);
    for (int i = 0; i < 16; ++i)
        if (x[i] != y[i]) return false;
    return true;
}

bool endsWithScxml(const CHAR16* name) {
    const CHAR16* ext = u".scxml";
    size_t n = 0, e = 6;
    while (name[n]) ++n;
    if (n < e) return false;
    for (size_t i = 0; i < e; ++i) {
        CHAR16 c = name[n - e + i];
        if (c >= u'A' && c <= u'Z') c = CHAR16(c - u'A' + u'a');
        if (c != ext[i]) return false;
    }
    return true;
}

// ---------- 檔案 ----------
EFI_FILE_PROTOCOL* openRoot() {
    EFI_LOADED_IMAGE_PROTOCOL* li = nullptr;
    EFI_STATUS st = gBS->HandleProtocol(gImage, &kLoadedImageGuid, reinterpret_cast<void**>(&li));
    if (EFI_ERROR(st)) halt(u"LoadedImage", st);

    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs = nullptr;
    st = gBS->HandleProtocol(li->DeviceHandle, &kSimpleFsGuid, reinterpret_cast<void**>(&fs));
    if (EFI_ERROR(st)) halt(u"SimpleFileSystem", st);

    EFI_FILE_PROTOCOL* root = nullptr;
    st = fs->OpenVolume(fs, &root);
    if (EFI_ERROR(st)) halt(u"OpenVolume", st);
    return root;
}

// 讀整個檔案到 LoaderData pages。回傳 false 表示找不到。
bool readFile(EFI_FILE_PROTOCOL* dir, const CHAR16* path, uint64_t& outBase, uint64_t& outSize) {
    EFI_FILE_PROTOCOL* f = nullptr;
    if (EFI_ERROR(dir->Open(dir, &f, path, EFI_FILE_MODE_READ, 0))) return false;

    uint64_t size = 0;
    f->SetPosition(f, ~0ull); // 移到檔尾取得大小
    f->GetPosition(f, &size);
    f->SetPosition(f, 0);

    EFI_PHYSICAL_ADDRESS addr = 0;
    UINTN pages = (size + 0xFFF) / 0x1000;
    if (pages == 0) pages = 1;
    EFI_STATUS st = gBS->AllocatePages(AllocateAnyPages, EfiLoaderData, pages, &addr);
    if (EFI_ERROR(st)) halt(u"AllocatePages(file)", st);

    UINTN n = size;
    st = f->Read(f, &n, reinterpret_cast<void*>(addr));
    f->Close(f);
    if (EFI_ERROR(st) || n != size) halt(u"Read", st);

    outBase = addr;
    outSize = size;
    return true;
}

// ---------- Kernel ELF ----------
uint64_t loadKernel(EFI_FILE_PROTOCOL* root) {
    uint64_t base = 0, size = 0;
    if (!readFile(root, u"\\NovaOS\\kernel.elf", base, size)) halt(u"missing \\NovaOS\\kernel.elf", EFI_NOT_FOUND);

    auto* eh = reinterpret_cast<const Elf64_Ehdr*>(base);
    if (size < sizeof(Elf64_Ehdr) || eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' ||
        eh->e_ident[3] != 'F' || eh->e_ident[4] != 2 /*ELFCLASS64*/)
        halt(u"kernel.elf is not ELF64", EFI_LOAD_ERROR);
#if defined(__x86_64__)
    if (eh->e_machine != EM_X86_64) halt(u"kernel arch mismatch", EFI_UNSUPPORTED);
#endif

    auto phdr = [&](uint16_t i) {
        return reinterpret_cast<const Elf64_Phdr*>(base + eh->e_phoff + uint64_t(i) * eh->e_phentsize);
    };

    // 一次配置涵蓋所有 PT_LOAD 的連續實體頁（各 segment 可能共用頁，逐段配置會重複配置而失敗）
    uint64_t lo = ~0ull, hi = 0;
    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        auto* ph = phdr(i);
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
        if (ph->p_paddr < lo) lo = ph->p_paddr;
        if (ph->p_paddr + ph->p_memsz > hi) hi = ph->p_paddr + ph->p_memsz;
    }
    if (lo >= hi) halt(u"kernel.elf has no PT_LOAD", EFI_LOAD_ERROR);
    EFI_PHYSICAL_ADDRESS region = lo & ~0xFFFull;
    UINTN regionPages = (hi - region + 0xFFF) / 0x1000;
    EFI_STATUS st = gBS->AllocatePages(AllocateAddress, EfiLoaderCode, regionPages, &region);
    if (EFI_ERROR(st)) halt(u"AllocatePages(kernel image)", st);

    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        auto* ph = phdr(i);
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;

        auto* dst = reinterpret_cast<uint8_t*>(ph->p_paddr);
        auto* src = reinterpret_cast<const uint8_t*>(base + ph->p_offset);
        for (uint64_t b = 0; b < ph->p_filesz; ++b) dst[b] = src[b];
        for (uint64_t b = ph->p_filesz; b < ph->p_memsz; ++b) dst[b] = 0; // .bss
    }
    gBS->FreePages(base, (size + 0xFFF) / 0x1000);
    return eh->e_entry;
}

// ---------- SCXML 開機模組 ----------
// EFI_FILE_INFO 佈局：Size(0) FileSize(8) PhysicalSize(16) 3×EFI_TIME(24..71) Attribute(72) FileName(80)
void loadScxmlModules(EFI_FILE_PROTOCOL* root, BootInfo* bi) {
    EFI_FILE_PROTOCOL* dir = nullptr;
    if (EFI_ERROR(root->Open(root, &dir, u"\\NovaOS\\modules", EFI_FILE_MODE_READ, 0))) {
        print(u"  (no \\NovaOS\\modules directory)\r\n");
        return;
    }

    alignas(8) uint8_t buf[512];
    for (;;) {
        UINTN n = sizeof(buf);
        if (EFI_ERROR(dir->Read(dir, &n, buf)) || n == 0) break;
        uint64_t attr = *reinterpret_cast<uint64_t*>(buf + 72);
        auto* name = reinterpret_cast<const CHAR16*>(buf + 80);
        if ((attr & 0x10) /*DIRECTORY*/ || !endsWithScxml(name)) continue;
        if (bi->boot_module_count >= kMaxBootModules) break;

        uint64_t base = 0, size = 0;
        if (!readFile(dir, name, base, size)) continue;

        BootModule& m = bi->modules[bi->boot_module_count++];
        m.base = base;
        m.size = size;
        size_t k = 0;
        for (; name[k] && k < sizeof(m.name) - 1; ++k) m.name[k] = char(name[k] < 0x80 ? name[k] : '?');
        m.name[k] = 0;

        print(u"  module: ");
        print(name);
        print(u" (");
        printDec(size);
        print(u" bytes)\r\n");
    }
    dir->Close(dir);
}

// 選用的開機檔（例如 kernel.statemap）：存在就載入並加入開機模組清單
void loadOptional(EFI_FILE_PROTOCOL* root, const CHAR16* path, const char* name, BootInfo* bi) {
    if (bi->boot_module_count >= kMaxBootModules) return;
    uint64_t base = 0, size = 0;
    if (!readFile(root, path, base, size)) return;
    BootModule& m = bi->modules[bi->boot_module_count++];
    m.base = base;
    m.size = size;
    size_t k = 0;
    for (; name[k] && k < sizeof(m.name) - 1; ++k) m.name[k] = name[k];
    m.name[k] = 0;
    print(u"  file: ");
    print(path);
    print(u" (");
    printDec(size);
    print(u" bytes)\r\n");
}

MemoryType mapType(uint32_t t) {
    switch (t) {
    case EfiConventionalMemory:
    case EfiBootServicesCode:
    case EfiBootServicesData: return MemoryType::Usable;
    case EfiLoaderCode: return MemoryType::KernelImage;
    case EfiLoaderData: return MemoryType::BootloaderReclaim;
    case EfiACPIReclaimMemory: return MemoryType::AcpiReclaim;
    case EfiACPIMemoryNVS: return MemoryType::AcpiNvs;
    case EfiMemoryMappedIO:
    case EfiMemoryMappedIOPortSpace: return MemoryType::Mmio;
    default: return MemoryType::Reserved;
    }
}

} // namespace

// ---------- 進入點 ----------
extern "C" EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE* st) {
    gImage = image;
    gST = st;
    gBS = st->BootServices;
    gBS->SetWatchdogTimer(0, 0, 0, nullptr);

    gST->ConOut->ClearScreen(gST->ConOut);
    print(u"NovaOS UEFI Loader v0.1  (J.A.R.V.I.S)\r\n");
    print(u"======================================\r\n");

    BootInfo* bi = nullptr;
    EFI_STATUS s = gBS->AllocatePool(EfiLoaderData, sizeof(BootInfo), reinterpret_cast<void**>(&bi));
    if (EFI_ERROR(s)) halt(u"AllocatePool(BootInfo)", s);
    for (size_t i = 0; i < sizeof(BootInfo); ++i) reinterpret_cast<uint8_t*>(bi)[i] = 0;
    bi->magic = kBootInfoMagic;
    bi->version = kBootInfoVersion;
    bi->arch = 0;

    // GOP
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = nullptr;
    if (!EFI_ERROR(gBS->LocateProtocol(&kGopGuid, nullptr, reinterpret_cast<void**>(&gop))) && gop) {
        auto* info = gop->Mode->Info;
        bi->framebuffer.base = gop->Mode->FrameBufferBase;
        bi->framebuffer.size = gop->Mode->FrameBufferSize;
        bi->framebuffer.width = info->HorizontalResolution;
        bi->framebuffer.height = info->VerticalResolution;
        bi->framebuffer.pixels_per_line = info->PixelsPerScanLine;
        bi->framebuffer.format = info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor   ? PixelFormat::RGBX8
                                 : info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ? PixelFormat::BGRX8
                                                                                              : PixelFormat::Other;
        print(u"[ok] GOP ");
        printDec(info->HorizontalResolution);
        print(u"x");
        printDec(info->VerticalResolution);
        print(u"\r\n");
    } else {
        print(u"[--] GOP not available\r\n");
    }

    // ACPI RSDP
    for (UINTN i = 0; i < gST->NumberOfTableEntries; ++i)
        if (guidEq(gST->ConfigurationTable[i].VendorGuid, kAcpi20TableGuid))
            bi->acpi_rsdp = reinterpret_cast<uint64_t>(gST->ConfigurationTable[i].VendorTable);
    print(u"[ok] ACPI RSDP ");
    printHex(bi->acpi_rsdp);
    print(u"\r\n");

    EFI_FILE_PROTOCOL* root = openRoot();
    uint64_t entry = loadKernel(root);
    print(u"[ok] kernel entry ");
    printHex(entry);
    print(u"\r\n");

    print(u"[..] loading SCXML modules\r\n");
    loadScxmlModules(root, bi);
    loadOptional(root, u"\\NovaOS\\kernel.statemap", "kernel.statemap", bi);
    root->Close(root);

    print(u"[..] ExitBootServices, jumping to kernel\r\n");

    // 記憶體地圖 → ExitBootServices（map key 失效時重試）
    UINTN mapSize = 0, mapKey = 0, descSize = 0;
    uint32_t descVer = 0;
    EFI_MEMORY_DESCRIPTOR* map = nullptr;
    for (int attempt = 0; attempt < 4; ++attempt) {
        mapSize = 0;
        gBS->GetMemoryMap(&mapSize, nullptr, &mapKey, &descSize, &descVer);
        mapSize += 8 * descSize; // AllocatePool 本身會讓地圖變大
        if (map) gBS->FreePool(map);
        s = gBS->AllocatePool(EfiLoaderData, mapSize, reinterpret_cast<void**>(&map));
        if (EFI_ERROR(s)) halt(u"AllocatePool(memmap)", s);
        s = gBS->GetMemoryMap(&mapSize, map, &mapKey, &descSize, &descVer);
        if (EFI_ERROR(s)) continue;

        // 先轉換（不能再呼叫任何 boot service）
        uint32_t count = 0;
        for (UINTN off = 0; off < mapSize && count < kMaxMemoryRegions; off += descSize) {
            auto* d = reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(reinterpret_cast<uint8_t*>(map) + off);
            bi->memory[count++] = {d->PhysicalStart, d->NumberOfPages, mapType(d->Type), 0};
        }
        bi->memory_region_count = count;

        s = gBS->ExitBootServices(gImage, mapKey);
        if (!EFI_ERROR(s)) break;
    }
    if (EFI_ERROR(s)) halt(u"ExitBootServices", s);

    // 從這裡開始 firmware 服務已不可用
    typedef __attribute__((sysv_abi, noreturn)) void (*KernelEntry)(BootInfo*);
    reinterpret_cast<KernelEntry>(entry)(bi);
}

// freestanding：編譯器可能自動產生 memset/memcpy 呼叫
extern "C" void* memset(void* d, int c, size_t n) {
    auto* p = static_cast<uint8_t*>(d);
    while (n--) *p++ = uint8_t(c);
    return d;
}
extern "C" void* memcpy(void* d, const void* s, size_t n) {
    auto* a = static_cast<uint8_t*>(d);
    auto* b = static_cast<const uint8_t*>(s);
    while (n--) *a++ = *b++;
    return d;
}
