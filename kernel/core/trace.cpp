#include <zeton/arch.h>
#include <zeton/kheap.h>
#include <zeton/mm.h>
#include <zeton/trace.h>
#include <zeton/trace_out.h>

namespace zeton::trace {

namespace {
volatile uint8_t* g_base = nullptr;

void put(uint8_t b) { g_base[kDataReg] = b; }
void put16(uint16_t v) { put(uint8_t(v)); put(uint8_t(v >> 8)); }
void put32(uint32_t v) { put16(uint16_t(v)); put16(uint16_t(v >> 16)); }
void put64(uint64_t v) { put32(uint32_t(v)); put32(uint32_t(v >> 32)); }
void puts(const char* s) { while (s && *s) put(uint8_t(*s++)); }
// z-debugd 也寫這個裝置，而且隨時會插進來：一筆要一次寫完。反過來不用防，開機這條執行緒是最低優先權，插不進它中間
struct Whole {
    const bool on = arch::irq_save();
    ~Whole() { arch::irq_restore(on); }
};
void commit() { *reinterpret_cast<volatile uint32_t*>(g_base + kCommitReg) = 1; }
} // namespace

void init(const BootInfo& bi) {
    g_base = nullptr;
    for (uint32_t i = 0; i < bi.memory_region_count; ++i)
        if (bi.memory[i].type == MemoryType::TraceDevice) g_base = static_cast<volatile uint8_t*>(mm::map_mmio(bi.memory[i].base, kPageSize));
}

bool enabled() { return g_base != nullptr; }
void release() { g_base = nullptr; }

void chart_register(int chart, const void* text, uint32_t size, const char* name) {
    if (!g_base) return;
    const Whole w;
    put(uint8_t(Type::Register));
    put(uint8_t(chart));
    put64(mm::v2p(text)); // 模擬器直接讀 RAM：要實體位址
    put32(size);
    puts(name);
    commit();
}

void chart_event(int chart, scxml::Trace type, uint16_t a, uint16_t b, const char* text) {
    if (!g_base || type > scxml::Trace::Exec) return;
    const Whole w;
    put(uint8_t(type)); // scxml::Trace 與 trace::Type 的值相同（2..7）
    put(uint8_t(chart));
    switch (type) {
    case scxml::Trace::Event: put(uint8_t(a)); puts(text); break;
    case scxml::Trace::Transition: put16(a); put16(b); puts(text); break;
    case scxml::Trace::Enter:
    case scxml::Trace::Exit: put16(a); break;
    case scxml::Trace::Error: puts(text); break;
    case scxml::Trace::Exec: put16(a); break;
    case scxml::Trace::Invoke:
    case scxml::Trace::Cancel: break; // 子圖自己的紀錄看得出來；上面不會送到這裡
    }
    commit();
}

bool poll_command(HostCommand& out) {
    if (!g_base) return false;
    auto reg = [](uint32_t off) { return *reinterpret_cast<volatile uint32_t*>(g_base + off); };
    auto cmd = Command(reg(kCmdReg));
    if (cmd == Command::None) return false;
    uint32_t len = reg(kLenReg);
    constexpr uint32_t kMax = 256 * 1024;
    char* buf = len <= kMax ? static_cast<char*>(kheap::arena().alloc(len + 1, 1)) : nullptr;
    if (!buf) {
        ack(Ack::BadRequest);
        return false;
    }
    for (uint32_t i = 0; i < len; ++i) buf[i] = char(g_base[kPayloadReg]);
    buf[len] = 0;
    uint32_t sep = 0;
    while (sep < len && buf[sep]) ++sep;
    if (sep == 0 || sep >= len) {
        ack(Ack::BadRequest);
        return false;
    }
    out.cmd = cmd;
    out.module = buf;
    out.body = buf + sep + 1;
    out.body_len = len - sep - 1;
    return true;
}

void ack(Ack code) {
    if (g_base) *reinterpret_cast<volatile uint32_t*>(g_base + kAckReg) = uint32_t(code);
}

} // namespace zeton::trace
