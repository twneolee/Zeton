// z-debugd 的幾個檔案共用的（設計：階段二 §5）
//
//   debugd.cpp    class debugd   主圖 z-debugd.scxml：序列埠現在給誰用
//   gdb.cpp       class gdb      z-gdb.scxml：和一個 gdb 的連線
//   target.cpp    class target   z-target.scxml：被除錯的一支服務，每支一個物件；要停住、要繼續都經過這裡
//   mailbox.cpp   class mailbox  z-mailbox.scxml：主機（模擬器面板）送來的命令
//   serial.cpp、flights.cpp      工具：序列埠；飛行紀錄和 trace 裝置
#pragma once
#include <zeton/words.h>
#include <zeton/boot_info.h>
#include <zeton/service.h>
#include <zeton/service_abi.h>
#include <zeton/sys.h>
#include <zeton/trace.h>

using namespace zeton;
constexpr uint32_t kMaxServices = svc::kMaxServices;
inline const svc::DebugDir& dir() { return *reinterpret_cast<const svc::DebugDir*>(svc::kDebugDirVa); }
inline const volatile svc::Status& status(uint32_t id) { return *reinterpret_cast<const volatile svc::Status*>(svc::kAllStatusVa + id * 0x1000); }
inline svc::Debug& settings(uint32_t id) { return *reinterpret_cast<svc::Debug*>(svc::kAllDebugVa + id * 0x1000); }
inline bool eq(const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }
inline uint32_t services() { return dir().count < kMaxServices ? dir().count : kMaxServices; }
int find_service(const char* name, uint32_t len); // 編號；-1 = 沒有

struct Text { // 拼一行字
    char b[160];
    uint32_t n = 0;
    Text& s(const char* t) { while (*t && n < sizeof b - 1) b[n++] = *t++; b[n] = 0; return *this; }
    Text& d(uint64_t v) { char t[21]; int i = 20; t[i] = 0; do t[--i] = char('0' + v % 10); while (v /= 10); return s(t + i); }
};

// 請 z-init 做（DebugOp）
inline uint64_t g_answer = 0;             // 上一次 ask 回覆的 MR1
inline uint32_t me() { return zt::id() - 1; } // 自己在陣列裡是第幾格。這支程式裡的 id 都是格子，送出去才換成服務編號
template <class... A> bool ask(svc::DebugOp op, uint32_t id, A... args) {
    for (;;) {
        sys::Msg m;
        m.tag = uint64_t(svc::kCallDebug) << 32 | 7;
        m.mr[0] = uint64_t(op) | uint64_t(svc::number_of_index(id)) << 8;
        int i = 1;
        ((m.mr[i++] = uint64_t(args)), ...);
        const auto s = sys::ipc(abi::Op::Call, svc::kSlotInit, m);
        if (s == abi::Status::Aborted) continue; // z-init 換人了：重送，做兩次也沒關係
        g_answer = m.mr[0];
        return s == abi::Status::Ok && m.tag >> 32 == 0;
    }
}

// ---- serial.cpp ----
void tx(char c);                       // 不改換行
void tx_ready();                       // 等到可以再送一個字
int rx();                              // 沒有字是 -1

// ---- flights.cpp ----
bool forward(uint32_t id);             // 飛行紀錄 → trace 裝置。true = 還有
void trace_reset();                    // 上一次可能死在寫到一半
void trace_chart(uint32_t id, uint64_t phys, uint32_t size); // 這支服務換了狀態圖，原文在這裡
void trace_stopped(uint32_t id);       // 告訴面板它停在停點
void keep_place(uint32_t id);          // 記著往回幾 KB 的位置，故障時才讀得出最後幾筆
void say_last(uint32_t id);            // 印出最後幾件事

// ---- target.cpp ----
enum Watcher : uint8_t { kGdb = 1, kPanel = 2 };
class target {
#if defined(__x86_64__)
    static constexpr uint8_t kTrap[] = {0xCC};
#elif defined(__aarch64__)
    static constexpr uint8_t kTrap[] = {0x00, 0x00, 0x20, 0xD4}; // brk #0
#else
    static constexpr uint8_t kTrap[] = {0x73, 0x00, 0x10, 0x00}; // ebreak
#endif
  public:
    static constexpr uint32_t kTrapLen = sizeof kTrap;
    static constexpr bool kTrapPassed = kTrapLen == 1;           // x86：停下來時 PC 已經過了斷點指令
#if defined(__x86_64__)
    static constexpr int kRegs = 18, kPc = 16;                   // rax rbx rcx rdx rsi rdi rbp rsp r8–r15 rip eflags
#elif defined(__aarch64__)
    static constexpr int kRegs = 34, kPc = 32;                   // x0–x30 sp pc cpsr
#else
    static constexpr int kRegs = 33, kPc = 32;                   // x0–x31 pc
#endif
  private:
    static constexpr int kGroups = (kRegs + 5) / 6;
    struct Patch { uint64_t va; uint8_t was[kTrapLen]; bool wanted, in; }; // wanted：gdb 要的；in：現在在程式裡。拿掉後 va 留著，認得出「剛拿掉的」

    uint32_t id = 0;
    uint64_t reg[kGroups * 6] = {};   // 停著時的暫存器
    bool parked = false, changed = false, stepping = false;
    uint64_t deadline = 0;            // 0 = 沒有在等
    Patch breaks[32] = {}, temp = {}; // temp：RISC-V 走一步用的
    svc::StopAt stops[svc::kMaxStops] = {};

    bool attach() const { return ask(svc::DebugOp::Attach, id); }
    bool read_regs();
    bool write_regs();
    uint8_t* page(uint64_t va, bool write) const;
    bool put(Patch& p);
    bool lift(Patch& p);
    bool lift_all();
    bool ours(uint64_t va) const;
    bool trap_at(uint64_t va);
    void fix_pc();
    bool soft_step();
    void write_stops();

  public:
    int session = -1;                 // 這份圖是第幾份；-1 = 沒開
    uint8_t watchers = 0;             // Watcher
    abi::FaultKind kind = {};         // 上一次為什麼停

    static target& of(uint32_t id);
    static target* by_session(int s);
    static void forget_pages();
    bool open();                      // 沒開的話開一份。false = 開不了
    void tick();

    void fill(msg::target::hold& m) { m.service = svc::number_of_index(id); }
    void fill(msg::target::resume& m) { m.service = svc::number_of_index(id); }
    void fill(msg::target::done& m) { m.service = svc::number_of_index(id); }
    void fill(msg::cmd::restart& m) { m.service = svc::number_of_index(id); }

    // ---- 圖上的 state ----
    ZT_ENTER(target, noting) { // 抄不到也沒關係：z-init 照樣重啟它
        say_last(id);
        zt::post("done");
    }
    ZT_ENTER(target, skipping);
    ZT_ON(target, watched, watch_off) { if (!watchers) zt::post("watchers.none"); }
    ZT_ENTER(target, joining);
    ZT_ENTER(target, running) { parked = false; }
    ZT_ON(target, running, cmd_halt) { kind = {}; } // 是我們要它停的，不是故障
    ZT_ENTER(target, holding) { deadline = sys::now() + zt::clock_hz(); }
    ZT_EXIT(target, holding) { deadline = 0; }
    ZT_ENTER(target, halted);
    ZT_ON(target, halted, cmd_continue) { stepping = false; }
    ZT_ON(target, halted, cmd_step) { stepping = true; }
    ZT_ENTER(target, resuming);
    ZT_ENTER(target, gone);
    ZT_ENTER(target, releasing);

    // ---- gdb、mailbox 用的工具 ----
    bool halted_now() const { return parked && zt::in(session, "halted"); }
    uint64_t get(int r) const { return reg[r]; }
    void set(int r, uint64_t v) { reg[r] = v; changed = true; }
    bool read(uint64_t va, uint8_t* d, uint32_t n) const;
    bool write(uint64_t va, const uint8_t* s, uint32_t n) const;
    bool add_break(uint64_t va);
    void del_break(uint64_t va);
    trace::Ack set_stop(const char* what);   // 種類 1 個字＋名稱
    trace::Ack clear_stop(const char* what); // 空的 = 全部
    bool has_stops() const { for (const auto& s : stops) if (s.kind != svc::Stop::None) return true; return false; }
};

// ---- gdb.cpp ----
class gdb {
    static constexpr uint32_t kMax = 1024;      // 封包最長
    char in[kMax + 1], out[kMax + 1];
    uint32_t len, n;
    int where;                                  // 0 等 $、1 內容、2 檢查碼第一個字、3 第二個
    uint8_t sum, want;
    uint8_t escapes;                            // 停著時連按了幾次 Ctrl+C
    bool no_ack, waiting;                       // waiting：gdb 在等「停了」的回答

    target& it() const { return target::of(id); }
    void add(const char* s) { while (*s && n < kMax) out[n++] = *s++; }
    void add_byte(uint8_t v);
    void send();
    void reply(const char* s) { n = 0; add(s); send(); }
    void say(const char* text);                 // 印在 gdb 的畫面上
    void say_stopped();
    void monitor(const char* hex);
    void packet();

  public:
    uint32_t id;                                // 看哪一支
    int session;                                // 這份圖是第幾份；-1 = 沒有連線

    void begin(uint32_t service);               // 進 GDB 模式以前：選好服務、忘掉上一個連線
    void take(uint8_t ch);                      // 序列埠來的一個字

    ZT_ENTER(gdb, halted);
    ZT_ON(gdb, session, target_gone);
    ZT_ON(gdb, connecting, halt_failed) { failed = true; }
    ZT_ON(gdb, going, halt_failed) { say("cannot stop it, press Ctrl-C again\n"); }
    bool failed;                                // 停不下來，沒有連上
};
extern gdb g_gdb;

// ---- mailbox.cpp ----
class mailbox {
    char text[160];
    uint32_t body;                              // 內容從哪裡開始
    uint32_t size;                              // host.reload：原文有幾個 byte，已經放在 kStageVa
    bool device;                                // 命令從 trace 裝置來的（不然是共用頁）：回答寫回同一邊
    void take(uint32_t cmd, uint32_t len, char (*next)(uint32_t));
    trace::Ack answer;
    void result(trace::Ack a);                  // 記住怎麼回答，送 done 或 error.*
    bool known();                               // 有這支服務，而且可以停

  public:
    int id, session;                            // 這個命令說的是哪一支；-1 = 沒有
    void tick();                                // 看信箱有沒有命令

    ZT_ENTER(mailbox, sending);
    ZT_ENTER(mailbox, arming);
    ZT_ENTER(mailbox, clearing);
    ZT_ENTER(mailbox, continuing);
    ZT_ENTER(mailbox, reloading);
    ZT_ON(mailbox, idle, host_unknown) { answer = trace::Ack::BadRequest; }
    ZT_ENTER(mailbox, answering);
};
extern mailbox g_mailbox;
