// Zeton — 核心和使用者空間之間的約定（設計 §7、§8）。兩邊都用這個檔案，改了要一起重編。
//
// 系統呼叫用 9 個暫存器：D（操作與權能編號）、tag、MR1–MR7。
//            D     tag   MR1–MR7
//   aarch64  x8    x0    x1–x7                         SVC #0
//   riscv64  t0    a0    a1–a7                         ecall
//   x86_64   rax   rdi   rsi rdx r10 r8 r9 r12 r13     SYSCALL（rcx、r11 會被弄掉）
//   D 進入：[7:0] 操作  [63:32] 權能編號      D 回來：[7:0] 狀態  [63:32] badge
//   tag   ：[2:0] 用到幾個 MR  [3] 帶一個權能  [63:32] label（對核心物件是方法編號）
#pragma once
#include <stdint.h>

namespace zeton::abi {

constexpr uint64_t kUserBase = 0x10000;            // 以下永遠不對映（抓空指標）
constexpr uint64_t kUserTop = 0x4000000000ull;     // 256 GB

enum class Op : uint8_t { Call = 0, ReplyRecv = 1, Send = 2, Recv = 3, TrySend = 4, TryRecv = 5, Reply = 6, SaveReply = 7, Yield = 8, DebugGetc = 13, DebugIpc = 14, DebugPutc = 15 };
// SaveReply：MR1 = 放 Reply 權能的格（要是空的）。Reply：權能編號 0 = 回覆目前的呼叫者，不然是那個 Reply 權能
// Send、TrySend 對 Notification：設定訊號，不等。權能有 badge 就是那些位元，沒有就由 MR1 指定（所以要發出去的都該加 badge）
// DebugGetc（開發版）：MR1 = 主控台收到的字，沒有是 ~0
// DebugIpc（開發版）：MR1 = 1 關掉 IPC 的快速路徑、0 打開

// 核心送出的訊息，tag 的 label。使用者送不出 0xFFFFFFF0 以上的，所以假造不了
constexpr uint32_t kLabelSignal = 0xFFFFFFFF; // MR1 = 訊號位元（取走就清掉）
constexpr uint32_t kLabelFault = 0xFFFFFFFE;  // MR1 = FaultKind、MR2 = pc、MR3 = 存取位址、MR4 = 1 讀 2 寫 3 執行、MR5 = 架構原始代碼
constexpr uint32_t kLabelLine = 1;       // DebugPutc：存到換行才一次印完
enum class FaultKind : uint8_t { Page = 1, Illegal, Break, Arith, Fpu, Other };
// 回覆故障訊息時的 label：暫存器都不變，從原指令重來／從 MR1 的位址繼續。其他的：不救了，停在 Faulted
constexpr uint32_t kFaultRetry = 0, kFaultResumeAt = 1, kFaultStop = 2;

enum class Status : uint8_t { Ok, BadCap, BadRights, BadOp, BadArg, NoMemory, SlotBusy, WouldBlock, Aborted, Again, NoTable };
// NoTable：中間層頁表還沒有；MR1 = 缺第幾層（用 MapTable 補一張，再試一次）

enum class Type : uint8_t {
    Null = 0,
    Untyped,       // object = 實體位址；extra = 用掉幾個 byte
    CNode,         // size_bits = 有 2^n 格
    Thread,
    AddressSpace,  // extra = 位址空間編號（aspace.h）
    PageTable,     // extra = 對映在哪裡 | 第幾層；不能複製
    Frame,         // object = 實體位址；extra = 對映在哪個虛擬位址
    Endpoint,
    Notification,
    Reply,
    IrqControl,
    IrqHandler,
    IoPort,        // object = 第一個 port、extra = 最後一個
    Power,         // 重開機。不能複製，也不能轉送
};

constexpr uint8_t kRead = 1, kWrite = 2, kExec = 4, kGrant = 8, kAllRights = 15;

// 對核心物件的方法。參數放 MR1 起；「格」都是呼叫者自己權能表裡的編號
enum class Method : uint32_t {
    // Untyped
    Retype = 1,           // 型別, size_bits, 目的 CNode 的格, 起始格, 個數
    // CNode（被呼叫的是目的那張；要有 W）
    Copy = 16,            // 目的格, 來源 CNode 的格（0 = 自己這張）, 來源格
    Mint,                 // 同上, 權利, badge。IoPort 的 badge 是「第一個 port | 最後一個 << 16」：縮小範圍
    Move,                 // 目的格, 來源 CNode 的格（0 = 自己這張）, 來源格
    Delete,               // 格
    Revoke,               // 格
    // Thread
    Configure = 32,       // CNode 的格, AddressSpace 的格, 故障端點的格（0 = 沒有）
    SetRegs,              // pc, sp, 第一個參數；執行緒不能正在跑
    GetRegs,              // → pc, sp, ThreadState
    SetPriority,          // 1–63，不能比呼叫者自己高
    Resume,
    Suspend,
    SetRecvSlot,          // 格：收到的權能放哪裡（要是空的才收得到）；0 = 不收
    BindNotification,     // Notification 的格（要有 R；0 = 解除）：在 Endpoint 上收的時候，有訊號也會醒
    SetTimer,             // 到期時間（時鐘的原始值；0 = 取消）, 訊號位元：到時對綁定的 Notification 發訊號，一次
    ReadRegs,             // 第幾組 → 6 個暫存器（順序見 arch_context.h 的 ctx_reg，和 gdb 相同）。沒有的是 0
    WriteRegs,            // 第幾組, 6 個值：只能在它停著的時候（沒在跑，或故障了等人回覆）。PC 要在使用者的範圍，旗標只改得到使用者改得到的
    SetStep,              // 1 = 下次跑的時候只跑一條指令，然後送出 Break 故障；自己會關掉。硬體沒有（RISC-V）回 BadOp
    // AddressSpace
    MapTable = 48,        // PageTable 的格, 虛擬位址 → 裝在第幾層
    Map,                  // Frame 的格, 虛擬位址, 權利（R、W、X；不能同時 W 和 X）, MapKind
    Unmap,                // Frame 或 PageTable 的格（它自己記得對映在哪個位址空間）
    // IoPort（x86）
    PortIn = 64,          // port, 寬度 1／2／4 → 值
    PortOut,              // port, 寬度, 值
    // IrqControl
    IrqGet = 72,          // 中斷號, 目的格（自己的權能表） → IrqHandler；一條線同時只有一份。拿到時是遮住的
    // IrqHandler
    IrqBind,              // Notification 的格（要有 W）, 訊號位元（權能有 badge 就用 badge）
    IrqAck,               // 解除遮罩。中斷來了核心就遮住那條線，處理完才 Ack
    // Frame
    SyncCode = 80,        // 這一頁的程式剛改過：讓 CPU 重新讀。要有 W
    GetPhys,              // → 實體位址。給模擬器讀 SCXML 原文、之後的驅動做 DMA
    // Power
    Reboot = 88,          // 把日誌收尾（收日誌的開機：整份顯示一遍、記成「正常結束」），然後重開機。會回來就是沒辦法重開
    // IrqControl
    GetMsi = 90,          // 目的格 → 要寫進裝置的位址、值。核心分一個沒人用的中斷給 MSI／MSI-X；只有 x86 有，其他回 BadOp
};

enum class MapKind : uint8_t { Default = 0, WriteCombine = 1 }; // Default：RAM 可快取、裝置不快取
enum class ThreadState : uint8_t { Inactive, Ready, Running, SendWait, RecvWait, ReplyWait, Faulted };

// ---- init 一開始拿到的（設計 §7.4）----
constexpr uint32_t kSlotCNode = 1, kSlotThread = 2, kSlotAddressSpace = 3, kSlotIrqControl = 4, kSlotIoPort = 5, kSlotInitInfo = 6, kSlotPower = 7,
                   kSlotOwnUntyped = 8, kSlotUntyped = 16, kSlotFixed = 800, // Untyped 最多放到這裡，後面是 z-init 自己分配的
                   kSlotFiles = 1024, kSlotFilesEnd = 4096, // 開機檔的頁框
                   kSlotImage = 28672;                      // 第一隻 z-init 自己的頁表、程式、堆疊從這裡起
constexpr uint64_t kInitInfoMagic = 0x4F464E495F54455Aull; // "ZET_INFO"

struct UntypedInfo {
    uint64_t base;      // 實體位址
    uint32_t slot;
    uint8_t size_bits, device, _pad[2];
};
struct InitInfo {
    uint64_t magic;
    uint32_t version, arch;            // arch 和 BootInfo 相同
    uint64_t clock_hz;
    uint64_t acpi_rsdp, dtb;           // 實體位址，0 = 沒有
    uint64_t fb_base, fb_size;         // 0 = 沒有畫面；在某塊裝置 Untyped 裡面
    uint32_t fb_width, fb_height, fb_stride, fb_format;
    uint32_t free_first, free_last;    // 空的格子（含頭尾）
    uint32_t image_first, image_last;  // init 自己的頁表、程式、堆疊的權能
    uint32_t untyped_count;
    uint32_t console_irq;              // 0 = 主控台沒有中斷
    uint32_t console_kind, trace;      // ConsoleKind，0 = 沒有序列埠可以交出去；trace：1 = 有 SCXML trace 裝置（模擬器）
    uint64_t console_base;             // UART 暫存器的實體位址，或 I/O port
    uint32_t log_boot, _pad[3];        // 1 = 這次開機是為了收日誌（畫面給日誌用）：z-init 時間到了要重開機
    UntypedInfo untyped[1];            // 接著有 untyped_count 筆
};
constexpr uint32_t kFilePages = 3;           // FileInfo
constexpr uint32_t kInitInfoPages = 4 + kFilePages; // 最後幾頁是 FileInfo
constexpr uint32_t kMaxUntyped = ((kInitInfoPages - kFilePages) * 4096 - sizeof(InitInfo)) / sizeof(UntypedInfo);
// z-init 要用的開機檔：z-init.elf、services.xml、services/ 底下的。每頁一個 Frame 權能，格子連續；name 是空的 = 沒有了
struct FileInfo {
    char name[48];
    uint64_t size, phys;               // 實體上連續：模擬器用實體位址讀 SCXML 原文
    uint32_t slot, pages;
};
constexpr uint32_t kMaxFiles = kFilePages * 4096 / sizeof(FileInfo) - 1; // 後面一定留一筆空的
static_assert(sizeof(FileInfo) == 72);

// ---- 核心交給 z-init、再轉給 z-debugd 的（階段二 §5.1）----
constexpr uint32_t kSlotKernel = 4096;       // 這格起
constexpr uint32_t kSlotKlog = kSlotKernel, kKlogPages = 9; // 核心日誌：第一頁 KlogCtl（可寫），後面是內容（唯讀）
constexpr uint32_t kSlotConsole = kSlotKernel + 16;         // 序列埠：x86 是 IoPort，其他是裝置 Frame
constexpr uint32_t kSlotTrace = kSlotKernel + 17;           // trace 裝置的 Frame
// 核心把日誌都寫進這個環。taken = 0：核心自己印到序列埠；1：有人（z-debugd）負責印。
// 那個人落後太多、死掉、或核心要停機時，核心從 printed 接著印，所以不會漏
struct KlogCtl {
    uint64_t magic;                          // kKlogMagic
    uint32_t size;                           // 內容幾個 byte（2 的次方）
    volatile uint32_t count;                 // 核心寫過幾個字（一直往上加）
    volatile uint32_t printed;               // 印到第幾個：誰在印誰更新
    volatile uint32_t taken;                 // 2：有人負責，但現在先不要印（序列埠正在給 GDB 用），核心也不要補印
    volatile uint32_t drawn;   // 終端機最下面有一行還沒打完的字（z-debugd 畫的）：要印日誌的人先清掉它
};
constexpr uint64_t kKlogMagic = 0x474F4C4B5F54455Aull; // "ZET_KLOG"
// 同一頁的後半：給 z-debugd 的命令，和 trace 裝置的信箱一樣。z-init 驗收用（QEMU、實機沒有那個裝置），z-debugd 做完把回答也寫在這裡
struct HostMail {
    static constexpr uint32_t kOffset = 1024, kTextMax = 2048;
    enum State : uint32_t { Empty = 0, Asked = 1, Answered = 2 };
    volatile uint32_t state;
    uint32_t cmd, ack, len;                  // trace::Command、trace::Ack
    char text[kTextMax + 1];                 // 服務名稱 '\0' 內容 '\0'
};
static_assert(HostMail::kOffset + sizeof(HostMail) <= 4096);

} // namespace zeton::abi
