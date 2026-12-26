// Zeton UEFI Loader（BOOTX64.EFI／BOOTAA64.EFI／BOOTRISCV64.EFI）
//
// 開機流程由 SCXML 狀態圖驅動（boot/scxml/loader.scxml，建置時內嵌；ESP 上有 \Zeton\loader.scxml 時改用那一份，
// 改流程不用重新編譯）。每個 state 對應一個動作，動作做完送出一個事件，狀態圖決定下一步：
//
//   banner → graphics → acpi → save_log → load_kernel → load_modules → exit_boot_services → handoff（final）
//                                       └── error.* ───────────────┴──────────────→ failed（final）
//
//   banner              印出版本、韌體
//   graphics            GOP → BootInfo.framebuffer，畫開機畫面（沒有 GOP：error.gop，繼續文字模式）
//   acpi                ACPI RSDP（2.0，沒有就 1.0）、DTB → BootInfo.platform（platform.cpp：主控台、中斷控制器、計時器）
//   save_log            有 \Zeton\logs 目錄才做事（實機除錯，見 zeton/logbox.h）：上次開機的日誌還在 RAM 裡就寫成檔案；
//                       準備一塊新的 logbox 給這次
//   load_kernel         \Zeton\kernel.elf（ELF64，依 p_paddr 放好）
//   load_modules        \Zeton\modules\*.scxml、\Zeton\kernel.statemap、\Zeton\z-init.elf、
//                       \Zeton\services.xml、\Zeton\services\*
//   exit_boot_services  記憶體地圖 → ExitBootServices（map key 失效：error.mapkey，狀態圖決定重試）
//   handoff             跳進 kernel（各架構的 zeton_loader_handoff）
//
// 沒有對應動作的 state（自己在 loader.scxml 加的）直接送 done，可以用 <log> 印訊息。
#include <zeton/state_action.h>
#include "elf64.h"
#include "loader.h"
#include "watch.h"
#if ZETON_LOADER_ARCH == 0 && !defined(ZETON_LOADER_TEST)
#define ZETON_WATCH 1
#endif
#include "platform.h"
#include <zeton/scxml/chart.h>

#include "loader_scxml.inc" // kEmbeddedLoaderScxml（CMake 由 boot/scxml/loader.scxml 產生）

namespace uefi {

namespace {

// 每次開機都找同樣的位址，才找得到上次留下的。128 MiB 以上：韌體和 kernel 多半用不到；低的留給 RAM 很少的機器
constexpr uint64_t kRamBase = kArchId == 0 ? 0 : kArchId == 1 ? 0x40000000 : 0x80000000;
constexpr uint64_t kLogBoxAt[] = {0x10000000, 0x14000000, 0x18000000, 0x0C000000, 0x08000000, 0x06000000};

constexpr int kMaxNodes = 24;

bool guid_eq(const EFI_GUID& a, const EFI_GUID& b) {
    const uint8_t* x = reinterpret_cast<const uint8_t*>(&a);
    const uint8_t* y = reinterpret_cast<const uint8_t*>(&b);
    for (int i = 0; i < 16; ++i)
        if (x[i] != y[i]) return false;
    return true;
}

bool ends_with_scxml(const CHAR16* name) {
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

MemoryType map_type(uint32_t t) {
    switch (t) {
    case EfiConventionalMemory:
    case EfiBootServicesCode:
    case EfiBootServicesData: return MemoryType::Usable;
    case EfiLoaderCode: // loader 自己的程式也是這一種；核心那一段看 C.ranges（exit_boot_services）
    case EfiLoaderData: return MemoryType::BootloaderReclaim;
    case EfiACPIReclaimMemory: return MemoryType::AcpiReclaim;
    case EfiACPIMemoryNVS: return MemoryType::AcpiNvs;
    case EfiMemoryMappedIO:
    case EfiMemoryMappedIOPortSpace: return MemoryType::Mmio;
    default: return MemoryType::Reserved;
    }
}

bool write_all(EFI_FILE_PROTOCOL* f, const void* p, uint64_t n) {
    auto* b = static_cast<const uint8_t*>(p);
    while (n) {
        UINTN k = n > 65536 ? 65536 : n;
        if (EFI_ERROR(f->Write(f, &k, b)) || !k) return false;
        b += k;
        n -= k;
    }
    return true;
}

} // namespace

class loader {
    struct Ctx {
        EFI_SYSTEM_TABLE* st = nullptr;
        EFI_BOOT_SERVICES* bs = nullptr;
        EFI_HANDLE image = nullptr;
        EFI_FILE_PROTOCOL* root = nullptr;
        BootInfo* bi = nullptr;
        uint64_t entry = 0;
        Range ranges[3 + kMaxAllModules] = {};
        uint32_t nranges = 0;
        int ebs_attempts = 0;
        LogBox* box = nullptr; // 這次開機的日誌
        bool exited = false;
        Line why; // 失敗原因
    };

    Ctx C;
    const char* event = "done"; // 這個 state 做完要送的事件
    void report(const char* e) { event = e; }

    void add_range(uint64_t base, uint64_t size) {
        if (C.nranges < sizeof(C.ranges) / sizeof(C.ranges[0])) C.ranges[C.nranges++] = {base, size};
    }

    void fail(const char* e, const char* msg, EFI_STATUS st = 0) {
        C.why.s(msg);
        if (st) C.why.s(" (status ").hex(st).c(')');
        report(e);
    }

    // ---------- 檔案 ----------
    EFI_FILE_PROTOCOL* open_root() {
        EFI_LOADED_IMAGE_PROTOCOL* li = nullptr;
        if (EFI_ERROR(C.bs->HandleProtocol(C.image, &kLoadedImageGuid, reinterpret_cast<void**>(&li))) || !li) return nullptr;
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs = nullptr;
        if (EFI_ERROR(C.bs->HandleProtocol(li->DeviceHandle, &kSimpleFsGuid, reinterpret_cast<void**>(&fs))) || !fs) return nullptr;
        EFI_FILE_PROTOCOL* root = nullptr;
        if (EFI_ERROR(fs->OpenVolume(fs, &root))) return nullptr;
        return root;
    }

    // 讀整個檔案到新配置的頁。回傳 EFI_NOT_FOUND 表示沒有這個檔案。
    EFI_STATUS read_file(EFI_FILE_PROTOCOL* dir, const CHAR16* path, uint32_t mem_type, uint64_t& base, uint64_t& size) {
        if (!dir) return EFI_NOT_FOUND;
        EFI_FILE_PROTOCOL* f = nullptr;
        if (EFI_ERROR(dir->Open(dir, &f, path, EFI_FILE_MODE_READ, 0))) return EFI_NOT_FOUND;
        size = 0;
        f->SetPosition(f, ~0ull); // 移到檔尾取得大小
        f->GetPosition(f, &size);
        f->SetPosition(f, 0);
        EFI_PHYSICAL_ADDRESS addr = 0;
        UINTN pages = size ? (size + 0xFFF) / 0x1000 : 1;
        EFI_STATUS st = C.bs->AllocatePages(AllocateAnyPages, EFI_MEMORY_TYPE(mem_type), pages, &addr);
        if (EFI_ERROR(st)) {
            f->Close(f);
            return st;
        }
        UINTN n = size;
        st = f->Read(f, &n, reinterpret_cast<void*>(addr));
        f->Close(f);
        if (EFI_ERROR(st) || n != size) {
            C.bs->FreePages(addr, pages);
            return EFI_ERROR(st) ? st : EFI_LOAD_ERROR;
        }
        base = addr;
        return EFI_SUCCESS;
    }

    // ---------- 動作：每個 state 一個。平常做完送 done，其他的用 report() ----------
    ZT_ENTER(loader, banner) {
        log().s("Zeton UEFI Loader ").s(kVersion).s(" (").s(kArchName).s(")  J.A.R.V.I.S").end();
        log().s("firmware: ").w(C.st->FirmwareVendor).s(" rev ").hex(C.st->FirmwareRevision).end();
#if defined(__x86_64__)
        uint32_t name[13] = {}, a = 0x80000000, b, c = 0, d; // 實機除錯：是哪一顆 CPU、韌體開了哪些保護
        asm volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
        if (a >= 0x80000004)
            for (uint32_t i = 0; i < 3; ++i) {
                name[i * 4] = 0x80000002 + i;
                asm volatile("cpuid" : "+a"(name[i * 4]), "=b"(name[i * 4 + 1]), "=c"(name[i * 4 + 2]), "=d"(name[i * 4 + 3]));
            }
        log().s("cpu: ").s(reinterpret_cast<const char*>(name)).end();
#endif
    }

    ZT_ENTER(loader, graphics) {
        EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = nullptr;
        if (EFI_ERROR(C.bs->LocateProtocol(&kGopGuid, nullptr, reinterpret_cast<void**>(&gop))) || !gop || !gop->Mode ||
            !gop->Mode->Info) {
            log().s("GOP: not available, text console only").end();
            return report("error.gop");
        }
        auto* info = gop->Mode->Info;
        Framebuffer& fb = C.bi->framebuffer;
        fb.base = gop->Mode->FrameBufferBase;
        fb.size = gop->Mode->FrameBufferSize;
        fb.width = info->HorizontalResolution;
        fb.height = info->VerticalResolution;
        fb.pixels_per_line = info->PixelsPerScanLine;
        fb.format = info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor   ? PixelFormat::RGBX8
                    : info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ? PixelFormat::BGRX8
                                                                                 : PixelFormat::Other;
        log().s("GOP: ").dec(fb.width).c('x').dec(fb.height).s(" @ ").hex(fb.base).s(fb.format == PixelFormat::Other ? " (unsupported pixel format)" : "").end();
        if (fb.format == PixelFormat::Other || fb.base == 0) return report("error.gop");
    }

    ZT_ENTER(loader, acpi) {
        uint64_t rsdp1 = 0;
        for (UINTN i = 0; i < C.st->NumberOfTableEntries; ++i) {
            const auto& t = C.st->ConfigurationTable[i];
            if (guid_eq(t.VendorGuid, kAcpi20TableGuid)) C.bi->acpi_rsdp = reinterpret_cast<uint64_t>(t.VendorTable);
            else if (guid_eq(t.VendorGuid, kAcpi10TableGuid)) rsdp1 = reinterpret_cast<uint64_t>(t.VendorTable);
            else if (guid_eq(t.VendorGuid, kDtbTableGuid)) C.bi->dtb = reinterpret_cast<uint64_t>(t.VendorTable);
        }
        if (!C.bi->acpi_rsdp) C.bi->acpi_rsdp = rsdp1;
        Line l = log();
        l.s("ACPI RSDP: ");
        if (C.bi->acpi_rsdp) l.hex(C.bi->acpi_rsdp).s(C.bi->acpi_rsdp == rsdp1 ? " (1.0)" : " (2.0)");
        else l.s("none");
        if (C.bi->dtb) l.s("   DTB: ").hex(C.bi->dtb);
        l.end();

        PlatformInfo& p = C.bi->platform;
        const char* how = nullptr;
        p.clock_hz = zeton_loader_clock_hz(C.bs, kArchId == 0 ? acpi_pm_timer(C.bi->acpi_rsdp) : 0, &how);
        uint64_t hart = 0;
#if defined(__riscv)
        struct RiscvBoot { uint64_t revision; EFI_STATUS(EFIAPI* GetBootHartId)(RiscvBoot*, UINTN*); }; // RISCV_EFI_BOOT_PROTOCOL
        RiscvBoot* rb = nullptr;
        UINTN id = 0;
        if (!EFI_ERROR(C.bs->LocateProtocol(&kRiscvBootGuid, nullptr, reinterpret_cast<void**>(&rb))) && rb && !EFI_ERROR(rb->GetBootHartId(rb, &id))) hart = id;
#endif
        platform_from_acpi(C.bi->acpi_rsdp, kArchId, p, hart);
        platform_from_dtb(C.bi->dtb, kArchId, p, hart);
        keep_dtb();
        if (p.console == ConsoleKind::None) { // 表格沒寫：x86 的 COM1 是慣例位址；RISC-V 可以請 SBI 韌體代印
            if constexpr (kArchId == 0) { p.console = ConsoleKind::Pc16550; p.console_base = 0x3F8; p.console_irq = 4; }
            if constexpr (kArchId == 2) p.console = ConsoleKind::Sbi;
        }
        log().s("platform: console ").s(console_name(p.console)).s(" @ ").hex(p.console_base).s(" irq ").dec(p.console_irq)
            .s(", ").s(irqchip_name(p.irqchip)).s(" @ ").hex(p.irqchip_base[0]).c('/').hex(p.irqchip_base[1])
            .s(", clock ").dec(p.clock_hz).s(" Hz, timer irq ").dec(p.timer_irq).end();
        if (how) log().s("clock: ").s(how).end();
    }

    ZT_ENTER(loader, load_kernel) {
        uint64_t base = 0, size = 0;
        EFI_STATUS st = read_file(C.root, u"\\Zeton\\kernel.elf", EfiLoaderData, base, size);
        if (st == EFI_NOT_FOUND) return fail("error.kernel.missing", "missing \\Zeton\\kernel.elf");
        if (EFI_ERROR(st)) return fail("error.kernel.read", "cannot read kernel.elf", st);

        auto* eh = reinterpret_cast<const Elf64_Ehdr*>(base);
        auto bad = [&](const char* ev, const char* msg) {
            C.bs->FreePages(base, (size + 0xFFF) / 0x1000);
            return fail(ev, msg);
        };
        if (size < sizeof(Elf64_Ehdr) || eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' ||
            eh->e_ident[3] != 'F' || eh->e_ident[4] != 2 /*ELFCLASS64*/ || eh->e_ident[5] != 1 /*LSB*/)
            return bad("error.kernel.format", "kernel.elf is not a little-endian ELF64 file");
        if (eh->e_machine != kElfMachine) {
            C.why.s("kernel.elf is for another CPU (e_machine ").dec(eh->e_machine).s(", loader is ").s(kArchName).c(')');
            C.bs->FreePages(base, (size + 0xFFF) / 0x1000);
            return report("error.kernel.arch");
        }
        if (uint64_t(eh->e_phoff) + uint64_t(eh->e_phnum) * eh->e_phentsize > size)
            return bad("error.kernel.format", "kernel.elf program headers out of range");

        auto phdr = [&](uint16_t i) {
            return reinterpret_cast<const Elf64_Phdr*>(base + eh->e_phoff + uint64_t(i) * eh->e_phentsize);
        };
        // 一次配置涵蓋所有 PT_LOAD 的連續實體頁（各 segment 可能共用頁，逐段配置會重複配置而失敗）
        uint64_t lo = ~0ull, hi = 0;
        bool relocatable = true; // 執行位址和載入位址不同 = kernel 自己開分頁，放在別的實體位址也能跑
        for (uint16_t i = 0; i < eh->e_phnum; ++i) {
            auto* ph = phdr(i);
            if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
            if (ph->p_offset + ph->p_filesz > size || ph->p_filesz > ph->p_memsz)
                return bad("error.kernel.format", "kernel.elf segment out of range");
            if (ph->p_vaddr == ph->p_paddr) relocatable = false;
            if (ph->p_paddr < lo) lo = ph->p_paddr;
            if (ph->p_paddr + ph->p_memsz > hi) hi = ph->p_paddr + ph->p_memsz;
        }
        if (lo >= hi) return bad("error.kernel.format", "kernel.elf has no PT_LOAD segment");
        EFI_PHYSICAL_ADDRESS region = lo & ~0xFFFull;
        UINTN pages = (hi - region + 0xFFF) / 0x1000;
        st = C.bs->AllocatePages(AllocateAddress, EfiLoaderCode, pages, &region);
        uint64_t shift = 0; // 實際位置 − 連結時的載入位址（2 MiB 的倍數；往低處搬時是繞回的負數）
        if (EFI_ERROR(st) && relocatable) {
            // 位址被占用：多要 2 MiB，在裡面挑對齊的位置，前後多的還回去
            constexpr uint64_t kBig = 0x200000;
            EFI_PHYSICAL_ADDRESS any = 0;
            UINTN all = pages + kBig / 0x1000 - 1;
            if (!EFI_ERROR(C.bs->AllocatePages(AllocateAnyPages, EfiLoaderCode, all, &any))) {
                uint64_t want = any + ((region - any) & (kBig - 1));
                UINTN head = (want - any) / 0x1000, tail = all - head - pages;
                if (head) C.bs->FreePages(any, head);
                if (tail) C.bs->FreePages(want + pages * 0x1000, tail);
                log().s("kernel address ").hex(region).s(" is in use, relocating to ").hex(want).end();
                shift = want - region;
                region = want;
                st = EFI_SUCCESS;
            }
        }
        if (EFI_ERROR(st)) {
            C.why.s("kernel address ").hex(lo & ~0xFFFull).s("-").hex(hi).s(" is not free RAM (status ").hex(st).c(')');
            C.bs->FreePages(base, (size + 0xFFF) / 0x1000);
            return report("error.kernel.alloc");
        }
        for (uint16_t i = 0; i < eh->e_phnum; ++i) {
            auto* ph = phdr(i);
            if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
            auto* dst = reinterpret_cast<uint8_t*>(ph->p_paddr + shift);
            auto* src = reinterpret_cast<const uint8_t*>(base + ph->p_offset);
            for (uint64_t b = 0; b < ph->p_filesz; ++b) dst[b] = src[b];
            for (uint64_t b = ph->p_filesz; b < ph->p_memsz; ++b) dst[b] = 0; // .bss
        }
        C.entry = eh->e_entry + shift; // 進入點是實體位址
        lo += shift;
        hi += shift;
        C.bs->FreePages(base, (size + 0xFFF) / 0x1000);
        add_range(region, pages * 0x1000);
        C.bi->kernel_phys = region;
        log().s("kernel.elf: ").bytes(size).s(" -> ").hex(lo).s("-").hex(hi).s(", entry ").hex(C.entry).end();
        if (C.entry < lo || C.entry >= hi) return fail("error.kernel.format", "kernel entry point outside the loaded image");
    }

    BootModule* add_module(const char* name, uint64_t base, uint64_t size) {
        if (C.bi->boot_module_count >= kMaxAllModules) return nullptr;
        BootModule& m = boot_module(*C.bi, C.bi->boot_module_count++);
        m.base = base;
        m.size = size;
        size_t k = 0;
        for (; name[k] && k < sizeof(m.name) - 1; ++k) m.name[k] = name[k];
        m.name[k] = 0;
        add_range(base, size);
        return &m;
    }

    // 韌體的 DTB 可能在交出控制權以後就當成空的記憶體：抄一份到 loader 自己的地方。只抄用到的部分（QEMU 的有 1 MB，大半是空的）
    // 抄不到就留著原來的位址：平台資訊已經讀好了，只是使用者空間不能再看
    void keep_dtb() {
        auto* from = reinterpret_cast<const uint8_t*>(C.bi->dtb);
        auto word = [](const uint8_t* p, uint32_t i) { p += i * 4; return uint64_t(p[0]) << 24 | uint64_t(p[1]) << 16 | uint64_t(p[2]) << 8 | p[3]; };
        if (!from || word(from, 0) != 0xD00DFEED) return;
        const uint64_t total = word(from, 1), st = word(from, 2) + word(from, 9), str = word(from, 3) + word(from, 8);
        const uint64_t size = align_up(st > str ? st : str, 8);
        if (size < 40 || size > total || size > 256u << 10) return;
        EFI_PHYSICAL_ADDRESS to = 0;
        if (EFI_ERROR(C.bs->AllocatePages(AllocateAnyPages, EfiLoaderData, (size + 0xFFF) / 0x1000, &to))) return;
        auto* d = reinterpret_cast<uint8_t*>(to);
        for (uint64_t i = 0; i < size; ++i) d[i] = from[i];
        for (int i = 0; i < 4; ++i) d[4 + i] = uint8_t(size >> (24 - 8 * i)); // 總長改成抄的長度
        add_range(to, size);
        C.bi->dtb = to;
    }

    // ---------- 上次開機的日誌 ----------
    // 寫成 log-NN.txt（第一個沒用過的編號；用完就蓋掉 99）。name 是最後的檔名
    // b.state = Loader 而且是這次開機的（now）：交接以前先存一份，之後不管發生什麼都有
    bool write_log(EFI_FILE_PROTOCOL* dir, const LogBox& b, CHAR16 (&name)[11], bool now = false) {
        EFI_FILE_PROTOCOL* f = nullptr;
        for (int i = 0; i < 100; ++i) {
            name[4] = CHAR16(u'0' + i / 10);
            name[5] = CHAR16(u'0' + i % 10);
            if (EFI_ERROR(dir->Open(dir, &f, name, EFI_FILE_MODE_READ, 0))) break;
            f->Close(f);
            if (i == 99 && !EFI_ERROR(dir->Open(dir, &f, name, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) f->Delete(f);
        }
        if (EFI_ERROR(dir->Open(dir, &f, name, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0))) return false;
        static const char* const how[] = {"", "the kernel printed nothing", "the kernel was still running (it hung, or the PC was reset)", "boot finished", "the kernel stopped with an error"};
        Line head;
        head.s("Zeton log (").s(kArchName).s("): ").s(now ? "loader only, written before starting the kernel" : how[uint32_t(b.state)]).s("\r\n\r\n");
        size_t n = 0;
        while (head.text()[n]) ++n;
        const uint64_t at = b.written % kLogBoxText;
        bool ok = write_all(f, head.text(), n);
        if (b.written > kLogBoxText) ok = ok && write_all(f, b.text + at, kLogBoxText - at); // 繞過一圈：舊的在後半
        ok = ok && write_all(f, b.text, at);
        ok = !EFI_ERROR(f->Flush(f)) && ok;
        f->Close(f);
        return ok;
    }

    // 等人按 B（這次照平常開機，看得到看板）或 Enter（這次一樣收日誌）。tenths：最多等幾個 0.1 秒，0 = 一直等。true = 按了 B
    bool wait_board(uint32_t tenths) {
        EFI_INPUT_KEY k;
        if (C.st->ConIn) C.st->ConIn->Reset(C.st->ConIn, false); // 之前按的不算
        for (uint32_t i = 0; !tenths || i < tenths; ++i) {
            if (C.st->ConIn && !EFI_ERROR(C.st->ConIn->ReadKeyStroke(C.st->ConIn, &k))) {
                if (k.UnicodeChar == u'b' || k.UnicodeChar == u'B') return true;
                if (k.UnicodeChar == 0x0D) return false;
            }
            C.bs->Stall(100000);
        }
        return false;
    }

    ZT_ENTER(loader, save_log) {
        EFI_FILE_PROTOCOL* dir = nullptr;
        if (!C.root || EFI_ERROR(C.root->Open(C.root, &dir, u"\\Zeton\\logs", EFI_FILE_MODE_READ, 0))) return;
        uint64_t box = 0;
        bool found = false;
        LogBox seen{}; // 沒找到時，第一個位址現在的開頭：看得出 RAM 是被清掉還是被改掉
        for (uint64_t off : kLogBoxAt) {
            EFI_PHYSICAL_ADDRESS a = kRamBase + off;
            if (EFI_ERROR(C.bs->AllocatePages(AllocateAddress, EfiLoaderData, kLogBoxBytes / 0x1000, &a))) continue; // 配置得到 = 真的是空閒的 RAM，才可以讀
            auto* b = reinterpret_cast<LogBox*>(a);
            if (!box) { seen.magic = b->magic; seen.version = b->version; seen.state = b->state; seen.written = b->written; seen.check = b->check; }
            if (logbox_valid(b)) {
                CHAR16 name[11] = u"log-00.txt";
                found = true;
                if (write_log(dir, *b, name)) log().s("previous boot: log saved to \\Zeton\\logs\\").w(name).end();
                else log().s("previous boot: cannot write \\Zeton\\logs\\").w(name).end();
                b->magic = 0; // 只存一次
                logbox_flush(b, 64);
            }
            if (box) C.bs->FreePages(a, kLogBoxBytes / 0x1000);
            else box = a;
        }
        dir->Close(dir);
        static const char* const ask = "Press Enter to collect another log, B for the normal screen, or switch the PC off.";
        Line l;
        if (found) l.s(log_last()).s(".  ").s(ask);
        else l.s("Collecting a log. Press B within 3 s for the normal screen instead.");
        log().s(found ? ask : l.text()).end();
        splash::status(l.text(), 0xFFD27F);
        if (wait_board(found ? 0 : 30)) {
            if (box) C.bs->FreePages(box, kLogBoxBytes / 0x1000);
            log().s("logs: B pressed, this boot is not recorded").end();
            return;
        }
        if (!box) { log().s("logs: no free RAM at the usual addresses, this boot is not recorded").end(); return; }
        if (!found) log().s("logs: nothing from a previous boot in RAM, found ").hex(seen.magic).s(" ").hex(seen.version).s(" ").hex(uint64_t(seen.state)).s(" ").hex(seen.written).s(" ").hex(seen.check).s(" at ").hex(box).end();
        logbox_init(reinterpret_cast<LogBox*>(box));
        C.box = reinterpret_cast<LogBox*>(box);
        log_attach(reinterpret_cast<LogBox*>(box));
        add_module(kLogBoxModule, box, kLogBoxBytes);
        log().s("logs: recording this boot at ").hex(box).end();
    }

    // 一個目錄裡的檔案全部載入。prefix：交給 kernel 的名稱前面加什麼
    void load_dir(const CHAR16* path, const char* prefix, bool only_scxml) {
        EFI_FILE_PROTOCOL* dir = nullptr;
        if (!C.root || EFI_ERROR(C.root->Open(C.root, &dir, path, EFI_FILE_MODE_READ, 0))) {
            log().s("modules: no ").w(path).s(" directory").end();
            return;
        }
        // EFI_FILE_INFO：Size(0) FileSize(8) PhysicalSize(16) 3×EFI_TIME(24..71) Attribute(72) FileName(80)
        alignas(8) uint8_t buf[512];
        for (;;) {
            UINTN n = sizeof(buf);
            if (EFI_ERROR(dir->Read(dir, &n, buf)) || n == 0) break;
            uint64_t attr = *reinterpret_cast<uint64_t*>(buf + 72);
            auto* wname = reinterpret_cast<const CHAR16*>(buf + 80);
            if ((attr & 0x10) /*DIRECTORY*/ || (only_scxml && !ends_with_scxml(wname))) continue;
            if (C.bi->boot_module_count >= kMaxAllModules) {
                log().s("modules: more than ").dec(kMaxAllModules).s(" files, skipping ").w(wname).end();
                continue;
            }
            uint64_t base = 0, size = 0;
            EFI_STATUS st = read_file(dir, wname, EfiLoaderData, base, size);
            if (EFI_ERROR(st)) {
                log().s("module ").w(wname).s(": read failed ").hex(st).end();
                continue;
            }
            Line name;
            name.s(prefix).w(wname);
            add_module(name.text(), base, size);
            log().s(only_scxml ? "module: " : "service: ").w(wname).s(" (").bytes(size).c(')').end();
        }
        dir->Close(dir);
    }

    ZT_ENTER(loader, load_modules) {
        load_dir(u"\\Zeton\\modules", "", true);
        load_dir(u"\\Zeton\\services", "services/", false); // 使用者空間服務的 ELF、statemap、替換用的狀態圖
        // 不是狀態圖的開機檔；沒有也能開（kernel 會說少了什麼）
        static const struct { const CHAR16* path; const char* name; } files[] = {
            {u"\\Zeton\\kernel.statemap", "kernel.statemap"},
            {u"\\Zeton\\z-init.elf", "z-init.elf"},
            {u"\\Zeton\\services.xml", "services.xml"},
        };
        for (auto& f : files) {
            uint64_t base = 0, size = 0;
            if (C.bi->boot_module_count >= kMaxAllModules || EFI_ERROR(read_file(C.root, f.path, EfiLoaderData, base, size))) continue;
            add_module(f.name, base, size);
            log().s("file: ").s(f.name).s(" (").bytes(size).c(')').end();
        }
        log().dec(C.bi->boot_module_count).s(" boot module(s) loaded").end();
    }

#if defined(__x86_64__)
    static void caps_lock_led() { // 鍵盤控制器：0xED 設燈，4 = Caps Lock。沒有就算了
        auto in = [](uint16_t p) { uint8_t v; asm volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; };
        auto out = [&](uint8_t v) {
            for (int i = 0; i < 100000 && in(0x64) & 2; ++i) {}
            asm volatile("outb %0, %1" ::"a"(v), "Nd"(uint16_t(0x60)));
            for (int i = 0; i < 100000 && !(in(0x64) & 1); ++i) {}
            in(0x60); // 0xFA
        };
        if (in(0x64) == 0xFF) return;
        out(0xED);
        out(4);
    }
#endif

    ZT_ENTER(loader, exit_boot_services) {
        if (++C.ebs_attempts > 4) return fail("error.exit", "ExitBootServices keeps failing");
        if (C.ebs_attempts == 1) {
            log().s("ExitBootServices, jumping to kernel").end();
#if ZETON_WATCH
            if (C.box) watch::prepare(C.bs, C.bi->platform.clock_hz);
#endif
            splash::status("saving the loader log"); // 每一步先寫在畫面上再做：卡住時，照片看得出卡在哪一步
            EFI_FILE_PROTOCOL* dir = nullptr;
            if (C.box && C.root && !EFI_ERROR(C.root->Open(C.root, &dir, u"\\Zeton\\logs", EFI_FILE_MODE_READ, 0))) { // 要在拿記憶體地圖以前
                CHAR16 name[11] = u"ldr-00.txt";
                write_log(dir, *C.box, name, true);
                dir->Close(dir);
            }
        }
        // 記憶體地圖的緩衝區和檔案都先準備好：從拿地圖到交出控制權，中間不叫韌體做別的事；失敗過一次以後，韌體只剩一部分能用
        UINTN map_key = 0, desc_size = 0;
        uint32_t desc_ver = 0;
        static UINTN room = 0;
        static EFI_MEMORY_DESCRIPTOR* map = nullptr;
        if (!map) {
            splash::status("reading the memory map");
            if (C.root) { C.root->Close(C.root); C.root = nullptr; }
            C.bs->GetMemoryMap(&room, nullptr, &map_key, &desc_size, &desc_ver);
            room += 64 * desc_size; // 配置本身會讓地圖變大；重試時也可能再多幾筆
            const EFI_STATUS got = C.bs->AllocatePool(EfiLoaderData, room, reinterpret_cast<void**>(&map));
            if (EFI_ERROR(got)) return fail("error.exit", "AllocatePool(memory map)", got);
        }
        set_node(F.active_node, splash::Node::Done); // 最後一次畫：接著就是 kernel 的畫面
        Line l;
        l.s("leaving firmware, starting kernel (try ").dec(uint64_t(C.ebs_attempts)).s(")");
        splash::status(l.text());
#if ZETON_WATCH
        bool forced = false;
        const uint64_t hpet = acpi_hpet(C.bi->acpi_rsdp);
#endif
        UINTN map_size = room;
        EFI_STATUS st = C.bs->GetMemoryMap(&map_size, map, &map_key, &desc_size, &desc_ver);
#if ZETON_WATCH
        if (!EFI_ERROR(st) && C.box) { // 收日誌的開機：韌體不回來也看得到停在哪，並且照樣往下開
            st = watch::exit_boot_services(C.bs, C.image, map_key, hpet);
            forced = st == watch::kStopped;
            if (forced) st = EFI_SUCCESS;
        } else
#endif
        if (!EFI_ERROR(st)) st = C.bs->ExitBootServices(C.image, map_key);
        if (EFI_ERROR(st)) return report("error.mapkey"); // map key 失效：地圖在中間變了，狀態圖決定要不要重試
        C.exited = true;
        // 從這裡起不碰畫面：頁表還是韌體的，新筆電的 framebuffer 在 4 GB 以上（Acer TMP214-54：256 GB），交出控制權後不保證還對映著
        splash::off();
        log_boot_services_exited();
#if ZETON_WATCH
        if (C.box) C.bi->flags |= forced ? kBootFlagStopped : kBootFlagHandedOver; // 日誌檔已經寫好了：交給 kernel 印
        if (C.box) watch::note(forced ? "Going on without the firmware." : "The firmware has handed over.");
        if (C.box) caps_lock_led(); // 收日誌的開機：燈亮 = 韌體交出控制權了（還沒有字可以看）
#endif
        // 相鄰同種類合併
        uint32_t count = 0;
        auto put = [&](uint64_t base, uint64_t end, MemoryType t) {
            if (count && C.bi->memory[count - 1].type == t && C.bi->memory[count - 1].base + C.bi->memory[count - 1].pages * 0x1000 == base) {
                C.bi->memory[count - 1].pages += (end - base) / 0x1000;
                return;
            }
            if (count == kMaxMemoryRegions) { C.bi->flags |= kBootFlagMemoryMapTruncated; return; } // kernel 印
            C.bi->memory[count++] = {base, (end - base) / 0x1000, t, 0};
        };
        for (UINTN off = 0; off < map_size; off += desc_size) {
            auto* d = reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(reinterpret_cast<uint8_t*>(map) + off);
            const MemoryType t = map_type(d->Type);
            const uint64_t end = d->PhysicalStart + d->NumberOfPages * 0x1000;
            for (uint64_t at = d->PhysicalStart; at < end;) { // loader 要來的記憶體裡，kernel 要留著的（核心、BootInfo、開機檔）切出來
                uint64_t stop = end;
                bool keep = false;
                for (uint32_t i = 0; i < C.nranges && t == MemoryType::BootloaderReclaim; ++i) {
                    const uint64_t from = C.ranges[i].base & ~0xFFFull, to = align_up(C.ranges[i].base + C.ranges[i].size, 0x1000);
                    if (from <= at && at < to) { keep = true; stop = to < end ? to : end; break; }
                    if (from > at && from < stop) stop = from;
                }
                put(at, stop, !keep ? t : d->Type == EfiLoaderCode ? MemoryType::KernelImage : MemoryType::BootModules);
                at = stop;
            }
        }
        C.bi->memory_region_count = count;
    }

    // ---------- 狀態圖 ----------
    struct Flow {
        scxml::Chart* chart = nullptr;
        int node_state[kMaxNodes] = {}; // 流程列：節點對應的 state 編號
        splash::Node node_st[kMaxNodes] = {};
        int nodes = 0;
        int active_node = -1;
        const char* entered = nullptr; // 這一步進入的 atomic state
        int entered_index = -1;
    };
    Flow F;

    int node_of(int state) {
        for (int i = 0; i < F.nodes; ++i)
            if (F.node_state[i] == state) return i;
        return -1;
    }

    void set_node(int i, splash::Node st) {
        if (i < 0) return;
        F.node_st[i] = st;
        splash::node(i, st, F.chart->state_id(F.node_state[i]));
    }

    static void hook_enter(void* self, int, const char* id) {
        Flow& F = static_cast<loader*>(self)->F;
        for (int i = 1; i < F.chart->state_count(); ++i)
            if (F.chart->is_atomic(i) && str_eq(F.chart->state_id(i), id)) {
                F.entered = F.chart->state_id(i);
                F.entered_index = i;
            }
    }

    static void hook_log(void*, int, const char* label, const char* expr) {
        Line l = log();
        l.s("[loader.scxml] ");
        if (label) l.s(label).s(expr ? ": " : "");
        if (expr) l.s(expr);
        l.end();
    }

    void repaint_nodes() {
        for (int i = 0; i < F.nodes; ++i) set_node(i, F.node_st[i]);
    }

    const char* last_state = "";
    const char* last_event = "";

    [[noreturn]] void halt_failed() {
        if (!C.why.text()[0]) C.why.s("'").s(last_event).s("' in state '").s(last_state).s("'");
        Line l = log();
        l.s("BOOT FAILED: ").s(C.why.text()[0] ? C.why.text() : "unknown error");
        l.end();
        splash::fail(C.why.text()[0] ? C.why.text() : "unknown error");
        set_node(F.active_node, splash::Node::Failed);
        if (!C.exited) {
            log().s("system halted").end();
            for (;;) C.bs->Stall(1000000);
        }
        for (;;) {
        }
    }

    [[noreturn]] void halt_early(const char* why, EFI_STATUS st) {
        log().s("BOOT FAILED: ").s(why).s(" (status ").hex(st).c(')').end();
        for (;;) C.bs->Stall(1000000);
    }

    bool load_chart(const char* text, size_t len, scxml::Arena& arena, const char** err) {
        const scxml::Hooks hooks = {this, nullptr, hook_enter, nullptr, hook_log};
        size_t mark = arena.used;
        F.chart = scxml::Chart::create(arena);
        if (F.chart && F.chart->load(text, len, arena, 0, hooks, err)) return true;
        if (!F.chart) *err = "out of memory";
        arena.used = mark;
        return false;
    }

  public:
    [[noreturn]] void run(EFI_HANDLE image, EFI_SYSTEM_TABLE* st) {
        C.image = image;
        C.st = st;
        C.bs = st->BootServices;
        C.bs->SetWatchdogTimer(0, 0, 0, nullptr);
        log_init(st);
        st->ConOut->ClearScreen(st->ConOut);

        // kernel 會一直用 BootInfo 和開機檔：記在 C.ranges，交給 kernel 的地圖上標成 BootModules。
        // 不用自訂的記憶體種類（0x80000000 以上）：標準准用，但有的韌體拿它當陣列索引，叫 ExitBootServices 就當掉（Acer TMP214-54，INSYDE）
        EFI_PHYSICAL_ADDRESS bi_addr = 0;
        UINTN bi_pages = (kBootInfoSpan + 0xFFF) / 0x1000;
        EFI_STATUS s = C.bs->AllocatePages(AllocateAnyPages, EfiLoaderData, bi_pages, &bi_addr);
        if (EFI_ERROR(s)) halt_early("AllocatePages(BootInfo)", s);
        C.bi = reinterpret_cast<BootInfo*>(bi_addr);
        for (size_t i = 0; i < kBootInfoSpan; ++i) reinterpret_cast<uint8_t*>(C.bi)[i] = 0;
        C.bi->magic = kBootInfoMagic;
        C.bi->version = kBootInfoVersion;
        C.bi->arch = kArchId;
        add_range(bi_addr, bi_pages * 0x1000);

        // 狀態圖：先找 ESP 上的 \Zeton\loader.scxml，沒有（或讀不懂）就用內嵌的
        constexpr UINTN kArenaSize = 128 * 1024;
        void* arena_mem = nullptr;
        s = C.bs->AllocatePool(EfiLoaderData, kArenaSize, &arena_mem);
        if (EFI_ERROR(s)) halt_early("AllocatePool(SCXML arena)", s);
        scxml::Arena arena{static_cast<uint8_t*>(arena_mem), kArenaSize, 0};

        C.root = open_root();
        const char* err = nullptr;
        bool loaded = false;
        uint64_t ov_base = 0, ov_size = 0;
        if (!EFI_ERROR(read_file(C.root, u"\\Zeton\\loader.scxml", EfiLoaderData, ov_base, ov_size))) {
            loaded = load_chart(reinterpret_cast<const char*>(ov_base), ov_size, arena, &err);
            if (loaded) log().s("flow: \\Zeton\\loader.scxml from ESP").end();
            else log().s("flow: \\Zeton\\loader.scxml rejected (").s(err ? err : "?").s("), using built-in").end();
        }
        if (!loaded && !load_chart(reinterpret_cast<const char*>(kEmbeddedLoaderScxml), sizeof(kEmbeddedLoaderScxml) - 1, arena, &err))
            halt_early(err ? err : "built-in loader.scxml", EFI_LOAD_ERROR);

        // 流程列：每個 atomic state 一個節點（failed 之類的失敗終點不列）
        for (int i = 1; i < F.chart->state_count() && F.nodes < kMaxNodes; ++i) {
            const char* id = F.chart->state_id(i);
            if (!F.chart->is_atomic(i) || (id[0] == 'f' && id[1] == 'a' && id[2] == 'i' && id[3] == 'l')) continue;
            F.node_state[F.nodes] = i;
            F.node_st[F.nodes++] = splash::Node::Pending;
        }

        Line footer;
        footer.s("Zeton UEFI Loader ").s(kVersion).s(" - ").s(kArchName);

        F.chart->start();
        for (int step = 0; step < 64; ++step) {
            const char* state = F.entered;
            int index = F.entered_index;
            F.entered = nullptr;
            if (!state) {
                C.why.s("loader.scxml has no transition for the last event");
                halt_failed();
            }
            if (state[0] == 'f' && state[1] == 'a' && state[2] == 'i' && state[3] == 'l') halt_failed(); // failed、failure…
            int n = node_of(index);
            if (n != F.active_node) {
                if (F.active_node >= 0 && F.node_st[F.active_node] == splash::Node::Active) set_node(F.active_node, splash::Node::Done);
                F.active_node = n;
            }
            set_node(n, splash::Node::Active);
            if (!F.chart->running()) { // 到了其他 final（handoff）：交給 kernel
                if (!C.exited) {
                    C.why.s("loader.scxml finished in '").s(state).s("' before exit_boot_services");
                    halt_failed();
                }
                if (!C.entry) {
                    C.why.s("loader.scxml finished without loading a kernel");
                    halt_failed();
                }
                splash::status("starting kernel");
                zeton_loader_handoff(C.entry, C.bi, C.ranges, C.nranges);
            }

            event = "done";
            bool found = false;
            zt::each_action("loader", zt::On::Enter, state, nullptr, [&](const zt::Binding& b) { b.fn(this); found = true; });
            if (!found) log().s("[loader.scxml] ").s(state).s(": no built-in action, done").end();

            // graphics 成功之後換成圖形畫面
            if (found && str_eq(state, "graphics") && str_eq(event, "done") && !splash::active()) {
                if (splash::init(C.bi->framebuffer)) {
                    log_use_conout(false);
                    if (st->ConOut->EnableCursor) st->ConOut->EnableCursor(st->ConOut, false);
                    splash::draw(F.nodes, footer.text());
                    repaint_nodes();
                    log().s("Zeton UEFI Loader ").s(kVersion).s(" (").s(kArchName).s(") - graphics ").dec(C.bi->framebuffer.width).c('x').dec(C.bi->framebuffer.height).end();
                } else {
                    event = "error.gop";
                }
            }
            if (event[0] == 'e' && !str_eq(event, "error.mapkey") && !str_eq(event, "error.gop") && C.why.text()[0]) {
                log().s(state).s(": ").s(event).s(" - ").s(C.why.text()).end();
            }
            splash::status(log_last()); // 流程列下方：這個動作最後一行日誌
            last_state = state;
            last_event = event;
            F.chart->send(event);
        }
        C.why.s("loader.scxml did not finish within 64 steps");
        halt_failed();
    }
};
static constinit loader g_loader;

extern "C" EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE* st) { g_loader.run(image, st); }

} // namespace uefi
