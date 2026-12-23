// Zeton — 權能（設計 §7）
//
// 使用者空間能用的一切都是「權能」：放在 CNode（權能表）裡的一格。核心不配置記憶體：開機時剩下的 RAM
// 全部變成 Untyped 權能，之後每個核心物件都是用 retype 從某塊 Untyped 切出來的。
//
// 衍生關係是一條串列加深度：某格的後代 = 串列上接在它後面、深度比它大的那些（到第一個不比它大的為止）。
// 新的後代插在父親的正後面。這樣撤銷只要一直刪「下一格」，不用找。
//
// 這個檔案不碰硬體，主機端可以單獨編譯測試（test/host/cap_test.cpp）。
#pragma once
#include <stdint.h>

namespace zeton::cap {

enum class Type : uint8_t {
    Null = 0,
    Untyped,       // object = 實體位址；extra = 用掉幾個 byte
    CNode,         // size_bits = 有 2^n 格
    Thread,
    AddressSpace,
    PageTable,
    Frame,         // object = 實體位址；extra = 對映在哪個虛擬位址
    Endpoint,
    Notification,
    Reply,
    IrqControl,
    IrqHandler,
    IoPort,
};

enum class Status : uint8_t { Ok, BadCap, BadRights, BadOp, BadArg, NoMemory, SlotBusy, WouldBlock, Aborted, Again };

constexpr uint8_t kRead = 1, kWrite = 2, kExec = 4, kGrant = 8, kAllRights = 15;
constexpr uint8_t kFlagDevice = 1; // 裝置位址：不清零，只能切成 Frame 和更小的裝置 Untyped

struct CapSlot {            // 64 bytes，一條 cache line
    uint64_t object;        // 核心位址（直接對映區）；Untyped、Frame 是實體位址
    Type type;
    uint8_t rights, size_bits, flags;
    uint32_t badge;
    uint64_t extra;
    uint32_t aspace, depth;
    CapSlot *prev, *next;
    // CNode 銷毀時借用第 0 格的這兩個欄位；和這一格的權能無關，清掉權能時不動
    CapSlot* dying_next;
    uint64_t dying_pos;     // [31:0] 清到第幾格、[63:32] 有幾格
};
static_assert(sizeof(CapSlot) == 64);

constexpr unsigned kMinUntypedBits = 6, kMaxUntypedBits = 47, kMaxCNodeBits = 15;
constexpr uint64_t kMaxZero = 2ull << 20; // 一次 retype 最多清零這麼多：決定核心最久多久不能中斷
constexpr unsigned kBudget = 64;          // 一次最多刪幾格；做不完回 Again，請再呼叫一次

// 這種物件占多少記憶體（2 的次方）；大小不合法回傳 0。size_bits 對固定大小的物件要給 0（Frame 給 12 或 21）
unsigned object_bits(Type t, unsigned size_bits);

// 從 cnode（CNode 權能）取第 i 格；不是 CNode 或超出範圍回傳 nullptr
CapSlot* slot(const CapSlot* cnode, uint64_t i);
bool has_children(const CapSlot* s);

// 切出 count 個物件，權能放進 dst 的第 start 格起（都要是空的）。做不到就什麼都不改
Status retype(CapSlot* untyped, Type t, unsigned size_bits, CapSlot* dst, uint64_t start, uint64_t count, unsigned budget = kBudget);
Status copy(CapSlot* dst, CapSlot* src, unsigned budget = kBudget);
// 複製並減少權利；badge 不是 0 時（只有還沒有 badge 的 Endpoint、Notification 可以）加上 badge
Status mint(CapSlot* dst, CapSlot* src, uint8_t rights, uint32_t badge, unsigned budget = kBudget);
Status move(CapSlot* dst, CapSlot* src, unsigned budget = kBudget);
Status del(CapSlot* s, unsigned budget = kBudget);    // 後代不刪，改掛到它的上一層
Status revoke(CapSlot* s, unsigned budget = kBudget); // 刪掉所有後代。s 自己也被連帶刪掉時回 Aborted

// 開機時放一個沒有祖先的權能（s 要是空的）
void put_root(CapSlot* s, Type t, uint64_t object, unsigned size_bits, uint8_t flags = 0);

} // namespace zeton::cap
