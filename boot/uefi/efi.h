// Zeton UEFI Loader — 精簡 UEFI 定義（依 UEFI Spec 2.10）
// 只宣告 loader 用到的部分；未使用的函式指標以 void* 佔位，保持結構偏移正確。
#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(__x86_64__)
#define EFIAPI __attribute__((ms_abi))
#else
#define EFIAPI
#endif

using EFI_STATUS = uint64_t;
using EFI_HANDLE = void*;
using EFI_EVENT = void*;
using UINTN = uint64_t;
using CHAR16 = char16_t;
using EFI_PHYSICAL_ADDRESS = uint64_t;

constexpr EFI_STATUS EFI_SUCCESS = 0;
constexpr EFI_STATUS EFI_ERROR_BIT = 0x8000000000000000ull;
constexpr EFI_STATUS EFI_LOAD_ERROR = EFI_ERROR_BIT | 1;
constexpr EFI_STATUS EFI_INVALID_PARAMETER = EFI_ERROR_BIT | 2;
constexpr EFI_STATUS EFI_UNSUPPORTED = EFI_ERROR_BIT | 3;
constexpr EFI_STATUS EFI_BUFFER_TOO_SMALL = EFI_ERROR_BIT | 5;
constexpr EFI_STATUS EFI_OUT_OF_RESOURCES = EFI_ERROR_BIT | 9;
constexpr EFI_STATUS EFI_NOT_READY = EFI_ERROR_BIT | 6;
constexpr EFI_STATUS EFI_NOT_FOUND = EFI_ERROR_BIT | 14;
inline bool EFI_ERROR(EFI_STATUS s) { return (s & EFI_ERROR_BIT) != 0; }

struct EFI_GUID {
    uint32_t d1;
    uint16_t d2;
    uint16_t d3;
    uint8_t d4[8];
};

struct EFI_TABLE_HEADER {
    uint64_t Signature;
    uint32_t Revision;
    uint32_t HeaderSize;
    uint32_t CRC32;
    uint32_t Reserved;
};

// ---- Memory ----
enum EFI_ALLOCATE_TYPE : uint32_t { AllocateAnyPages, AllocateMaxAddress, AllocateAddress };

enum EFI_MEMORY_TYPE : uint32_t {
    EfiReservedMemoryType,
    EfiLoaderCode,
    EfiLoaderData,
    EfiBootServicesCode,
    EfiBootServicesData,
    EfiRuntimeServicesCode,
    EfiRuntimeServicesData,
    EfiConventionalMemory,
    EfiUnusableMemory,
    EfiACPIReclaimMemory,
    EfiACPIMemoryNVS,
    EfiMemoryMappedIO,
    EfiMemoryMappedIOPortSpace,
    EfiPalCode,
    EfiPersistentMemory,
};

struct EFI_MEMORY_DESCRIPTOR {
    uint32_t Type;
    uint32_t _pad;
    EFI_PHYSICAL_ADDRESS PhysicalStart;
    uint64_t VirtualStart;
    uint64_t NumberOfPages;
    uint64_t Attribute;
};

// ---- Console ----
struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    EFI_STATUS(EFIAPI* Reset)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, bool);
    EFI_STATUS(EFIAPI* OutputString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, const CHAR16*);
    void* TestString;
    void* QueryMode;
    void* SetMode;
    EFI_STATUS(EFIAPI* SetAttribute)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, UINTN);
    EFI_STATUS(EFIAPI* ClearScreen)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*);
    EFI_STATUS(EFIAPI* SetCursorPosition)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, UINTN, UINTN);
    EFI_STATUS(EFIAPI* EnableCursor)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, bool);
    void* Mode;
};

// ---- Device Path（只用到開頭與檔案路徑節點）----
struct EFI_DEVICE_PATH_PROTOCOL {
    uint8_t Type;       // 4 = Media、0x7F = End
    uint8_t SubType;    // Media 4 = 檔案路徑；End 0xFF = 整條結束
    uint8_t Length[2];
};

// ---- Console input ----
struct EFI_INPUT_KEY {
    uint16_t ScanCode;  // 1 上、2 下、0x17 Esc
    CHAR16 UnicodeChar; // Enter = 0x0D
};
struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
    EFI_STATUS(EFIAPI* Reset)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL*, bool);
    EFI_STATUS(EFIAPI* ReadKeyStroke)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL*, EFI_INPUT_KEY*);
    void* WaitForKey;
};

enum EFI_LOCATE_SEARCH_TYPE : uint32_t { AllHandles, ByRegisterNotify, ByProtocol };

// ---- Boot Services ----
struct EFI_BOOT_SERVICES {
    EFI_TABLE_HEADER Hdr;
    void* RaiseTPL;
    void* RestoreTPL;
    EFI_STATUS(EFIAPI* AllocatePages)(EFI_ALLOCATE_TYPE, EFI_MEMORY_TYPE, UINTN, EFI_PHYSICAL_ADDRESS*);
    EFI_STATUS(EFIAPI* FreePages)(EFI_PHYSICAL_ADDRESS, UINTN);
    EFI_STATUS(EFIAPI* GetMemoryMap)(UINTN*, EFI_MEMORY_DESCRIPTOR*, UINTN*, UINTN*, uint32_t*);
    EFI_STATUS(EFIAPI* AllocatePool)(EFI_MEMORY_TYPE, UINTN, void**);
    EFI_STATUS(EFIAPI* FreePool)(void*);
    void* CreateEvent;
    void* SetTimer;
    void* WaitForEvent;
    void* SignalEvent;
    void* CloseEvent;
    void* CheckEvent;
    void* InstallProtocolInterface;
    void* ReinstallProtocolInterface;
    void* UninstallProtocolInterface;
    EFI_STATUS(EFIAPI* HandleProtocol)(EFI_HANDLE, const EFI_GUID*, void**);
    void* Reserved;
    void* RegisterProtocolNotify;
    void* LocateHandle;
    void* LocateDevicePath;
    void* InstallConfigurationTable;
    EFI_STATUS(EFIAPI* LoadImage)(bool, EFI_HANDLE, EFI_DEVICE_PATH_PROTOCOL*, void*, UINTN, EFI_HANDLE*);
    EFI_STATUS(EFIAPI* StartImage)(EFI_HANDLE, UINTN*, CHAR16**);
    void* Exit;
    EFI_STATUS(EFIAPI* UnloadImage)(EFI_HANDLE);
    EFI_STATUS(EFIAPI* ExitBootServices)(EFI_HANDLE, UINTN);
    void* GetNextMonotonicCount;
    EFI_STATUS(EFIAPI* Stall)(UINTN);
    EFI_STATUS(EFIAPI* SetWatchdogTimer)(UINTN, uint64_t, UINTN, CHAR16*);
    void* ConnectController;
    void* DisconnectController;
    void* OpenProtocol;
    void* CloseProtocol;
    void* OpenProtocolInformation;
    void* ProtocolsPerHandle;
    EFI_STATUS(EFIAPI* LocateHandleBuffer)(EFI_LOCATE_SEARCH_TYPE, const EFI_GUID*, void*, UINTN*, EFI_HANDLE**);
    EFI_STATUS(EFIAPI* LocateProtocol)(const EFI_GUID*, void*, void**);
    void* InstallMultipleProtocolInterfaces;
    void* UninstallMultipleProtocolInterfaces;
    void* CalculateCrc32;
    void* CopyMem;
    void* SetMem;
    void* CreateEventEx;
};

struct EFI_CONFIGURATION_TABLE {
    EFI_GUID VendorGuid;
    void* VendorTable;
};

struct EFI_SYSTEM_TABLE {
    EFI_TABLE_HEADER Hdr;
    CHAR16* FirmwareVendor;
    uint32_t FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL* ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* ConOut;
    EFI_HANDLE StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* StdErr;
    void* RuntimeServices;
    EFI_BOOT_SERVICES* BootServices;
    UINTN NumberOfTableEntries;
    EFI_CONFIGURATION_TABLE* ConfigurationTable;
};

// ---- Loaded Image ----
struct EFI_LOADED_IMAGE_PROTOCOL {
    uint32_t Revision;
    EFI_HANDLE ParentHandle;
    EFI_SYSTEM_TABLE* SystemTable;
    EFI_HANDLE DeviceHandle;
    void* FilePath;
    void* Reserved;
    uint32_t LoadOptionsSize;
    void* LoadOptions;
    void* ImageBase;
    uint64_t ImageSize;
    EFI_MEMORY_TYPE ImageCodeType;
    EFI_MEMORY_TYPE ImageDataType;
    void* Unload;
};

// ---- File System ----
constexpr uint64_t EFI_FILE_MODE_READ = 0x1;
constexpr uint64_t EFI_FILE_MODE_WRITE = 0x2;
constexpr uint64_t EFI_FILE_MODE_CREATE = 0x8000000000000000ull;

struct EFI_FILE_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS(EFIAPI* Open)(EFI_FILE_PROTOCOL*, EFI_FILE_PROTOCOL**, const CHAR16*, uint64_t, uint64_t);
    EFI_STATUS(EFIAPI* Close)(EFI_FILE_PROTOCOL*);
    EFI_STATUS(EFIAPI* Delete)(EFI_FILE_PROTOCOL*); // 刪掉並關閉
    EFI_STATUS(EFIAPI* Read)(EFI_FILE_PROTOCOL*, UINTN*, void*);
    EFI_STATUS(EFIAPI* Write)(EFI_FILE_PROTOCOL*, UINTN*, const void*);
    EFI_STATUS(EFIAPI* GetPosition)(EFI_FILE_PROTOCOL*, uint64_t*);
    EFI_STATUS(EFIAPI* SetPosition)(EFI_FILE_PROTOCOL*, uint64_t);
    void* GetInfo;
    void* SetInfo;
    EFI_STATUS(EFIAPI* Flush)(EFI_FILE_PROTOCOL*);
};

struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS(EFIAPI* OpenVolume)(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL*, EFI_FILE_PROTOCOL**);
};

// ---- Graphics Output ----
enum EFI_GRAPHICS_PIXEL_FORMAT : uint32_t {
    PixelRedGreenBlueReserved8BitPerColor,
    PixelBlueGreenRedReserved8BitPerColor,
    PixelBitMask,
    PixelBltOnly,
};

struct EFI_GRAPHICS_OUTPUT_MODE_INFORMATION {
    uint32_t Version;
    uint32_t HorizontalResolution;
    uint32_t VerticalResolution;
    EFI_GRAPHICS_PIXEL_FORMAT PixelFormat;
    uint32_t PixelInformation[4];
    uint32_t PixelsPerScanLine;
};

struct EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE {
    uint32_t MaxMode;
    uint32_t Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    UINTN SizeOfInfo;
    EFI_PHYSICAL_ADDRESS FrameBufferBase;
    UINTN FrameBufferSize;
};

struct EFI_GRAPHICS_OUTPUT_PROTOCOL {
    void* QueryMode;
    void* SetMode;
    void* Blt;
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE* Mode;
};

// ---- Serial I/O（圖形畫面時，日誌改直接寫序列埠，免得 ConOut 的文字蓋掉開機畫面）----
struct EFI_SERIAL_IO_PROTOCOL {
    uint32_t Revision;
    void* Reset;
    void* SetAttributes;
    void* SetControl;
    void* GetControl;
    EFI_STATUS(EFIAPI* Write)(EFI_SERIAL_IO_PROTOCOL*, UINTN*, const void*);
    void* Read;
    void* Mode;
};

// ---- GUIDs ----
inline constexpr EFI_GUID kDevicePathGuid = {0x09576e91, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
inline constexpr EFI_GUID kLoadedImageGuid = {0x5B1B31A1, 0x9562, 0x11d2, {0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
inline constexpr EFI_GUID kSimpleFsGuid = {0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
inline constexpr EFI_GUID kRiscvBootGuid = {0xccd15fec, 0x6f73, 0x4eec, {0x83, 0x95, 0x3e, 0x69, 0xe4, 0xb9, 0x40, 0xbf}};
inline constexpr EFI_GUID kGopGuid = {0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}};
inline constexpr EFI_GUID kSerialIoGuid = {0xBB25CF6F, 0xF1D4, 0x11D2, {0x9A, 0x0C, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0xFD}};
inline constexpr EFI_GUID kAcpi10TableGuid = {0xeb9d2d30, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}};
inline constexpr EFI_GUID kDtbTableGuid = {0xb1b621d5, 0xf19c, 0x41a5, {0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0}};
inline constexpr EFI_GUID kAcpi20TableGuid = {0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}};
