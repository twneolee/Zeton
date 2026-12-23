// Zeton z-init — 另一隻自己：同一份 z-init.elf，共用權能表，位址空間獨立
//
// 備的要比主的高一級（63／62）：主的卡在迴圈裡不放 CPU 時，備的才醒得來。
// 但沒有人能把別人設得比自己高，所以主的（62）本來重建不出 63 的備援。做法是**執行緒物件一直留著重用**：
// 它的優先權是第一隻還在 63 時設的，重建時只換位址空間和暫存器。因此執行緒物件不從那隻自己的記憶體切。
#include "init.h"

namespace zeton::zi {

namespace {
int peer() { return 1 - g_me; }
} // namespace

void teardown_peer() {
    const auto& p = kInstance[peer()];
    call(p.thread, Method::BindNotification, 0);
    call(p.thread, Method::Suspend);
    const uint32_t first = kInstanceSlots + uint32_t(peer()) * kSlotsPerInstance;
    for (uint32_t i = 0; i < kSlotsPerInstance; ++i) call(kSelf, Method::Delete, first + i); // 裡面有大家共用的東西的複本，撤銷 ut 帶不走
    call(kSelf, Method::Revoke, p.ut);
    if (call(p.thread, Method::Suspend) != Status::Ok) call(kSelf, Method::Move, p.thread, 0, kSpareThread); // 核心建立的第一隻，執行緒在它自己的記憶體裡，剛剛一起沒了
}

bool build_peer() {
    const int id = peer();
    const auto& p = kInstance[id];
    const FileInfo* file = find_file("z-init.elf");
    if (!file) { g_why = "no z-init.elf to copy"; return false; }
    teardown_peer();
    Space s{p.space, p.ut, kInstanceSlots + uint32_t(id) * kSlotsPerInstance, kInstanceSlots + uint32_t(id + 1) * kSlotsPerInstance};
    uint64_t entry = 0;
    if (!make(s, Type::AddressSpace, 0, p.space) || !load_elf(s, {file_data(file), file->size}, &entry, kInfoVa + 0x100000, kStackTop - 0x200000, 400)) return false;
    for (uint64_t i = 1; i <= kStackPages; ++i)
        if (!new_page(s, kStackTop - i * kPage, R | W, nullptr, 0)) return false;
    for (uint64_t i = abi::kInitInfoPages; i--;) { // 第一頁最後做：要寫用到哪一格
        alignas(16) static uint8_t page[kPage];
        memcpy(page, reinterpret_cast<const void*>(kInfoVa + i * kPage), kPage);
        if (!i) {
            auto* info = reinterpret_cast<InitInfo*>(page);
            info->image_first = kInstanceSlots + uint32_t(id) * kSlotsPerInstance;
            info->image_last = s.next - 1;
        }
        if (!new_page(s, kInfoVa + i * kPage, R, page, kPage, 0, i ? 0 : kInstanceInfo[id])) return false;
    }
    uint64_t top = kStackTop;
#if defined(__x86_64__)
    top -= 16;
#endif
    const uint64_t before = table().beat[id];
    call(p.thread, Method::SetPriority, 63); // 我自己還是 63 的時候（剛開機、剛接手）才設得了；之後它本來就是
    if (call(p.thread, Method::Configure, kSelf, p.space, kPeerEp) != Status::Ok ||
        call(p.thread, Method::SetRegs, entry, top, kInfoVa | 1 | uint64_t(id) << 1) != Status::Ok || call(p.thread, Method::Resume) != Status::Ok) { g_why = "cannot start the thread"; return false; }
    if (call(kInstance[g_me].thread, Method::SetPriority, 62) != Status::Ok) { g_why = "cannot lower my priority"; return false; }
    for (uint64_t t0 = now(); table().beat[id] == before;) {
        if (now() - t0 > 2000 * ms()) { g_why = "it does not come up"; return false; }
        yield();
    }
    return true;
}

void check_peer() {
    static uint64_t last = 0, since = 0, alone = 0;
    if (role_in("alone")) { // 建不出備援：照樣監督，10 秒後再試
        if (!alone) alone = now();
        if (now() - alone > 10 * g_info->clock_hz && find_file("z-init.elf")) { alone = 0; role("retry"); }
        return;
    }
    alone = 0;
    const uint64_t b = table().beat[peer()];
    if (b != last || !since) { last = b; since = now(); return; }
    Msg r;
    const bool dead = invoke(&r, kInstance[peer()].thread, Method::GetRegs) != Status::Ok || ThreadState(r.mr[2]) == ThreadState::Faulted;
    if (!dead && now() - since < 1000 * ms()) return;
    since = 0;
    Line().s("[z-init] the standby ").s(dead ? "died" : "is stuck").s(", building a new one").end();
    table().rebuilt = table().rebuilt + 1;
    role(dead ? "peer.fault" : "peer.stalled");
}

} // namespace zeton::zi
