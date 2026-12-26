// Zeton libs/scxml — freestanding SCXML 直譯器（kernel、loader 和使用者空間的服務共用）
//
// 演算法與 emulator/web/js/scxml/interpreter.js 相同（W3C SCXML 1.0 附錄 D）。
// 不用例外、RTTI、標準函式庫；所有記憶體來自呼叫者提供的 Arena。
//
// 支援：<state> <parallel> <final> <initial>、initial 屬性、<transition event cond target type>、
//       <onentry> <onexit>、可執行內容 <raise> <send event target> <log label expr> <if>/<elseif>/<else>、
//       事件比對（前綴、*）、eventless 轉移、內部 / 外部佇列、done.state.<id>、error.execution
// cond 只支援 In('id')、!In('id')、true、false（kernel 沒有 ECMAScript）
//       <invoke id type src>：宿主給了 on_invoke 才支援（kernel 沒給，載入時拒絕）；src、id 只收固定文字
// 不支援（會回報 error.execution 並略過）：<assign> <script> <foreach>、datamodel 運算式；<history> 載入時拒絕
//
// 狀態編號：<scxml> 根為 0，其餘 <state>/<parallel>/<final> 依文件前序編號 1、2、3…
// 與 JS 直譯器相同，trace 紀錄只傳編號，模擬器用同一份 .scxml 對回名稱。
#pragma once
#include <zeton/scxml/xml.h>

namespace zeton::scxml {

constexpr int kMaxStates = 64;        // 含根；configuration 用 64 位元 bitset
constexpr int kMaxTransitions = 128;
constexpr int kQueueDepth = 32;
constexpr int kMaxInvokes = 16;
using Mask = uint64_t;

// Exec：即將執行一個可執行元素（a = 文件順序的編號，見 number_exec）；模擬器用它停在 executable content
// Invoke／Cancel：a = state 編號，text = invoke 的 id（kernel 不會有）
enum class Trace : uint8_t { Event = 2, Transition = 3, Enter = 4, Exit = 5, Error = 6, Exec = 7, Invoke = 8, Cancel = 9 };
enum class EventKind : uint8_t { External = 0, Internal = 1, Platform = 2 };

struct Hooks {
    void* ctx = nullptr;
    // a / b：Event → (kind, 0)、Transition → (來源 state 編號, 在來源中的序號)、Enter/Exit → (state 編號, 0)、
    //        Exec → (可執行元素編號, 0)
    void (*trace)(void* ctx, int chart, Trace type, uint16_t a, uint16_t b, const char* text) = nullptr;
    void (*on_enter)(void* ctx, int chart, const char* state_id) = nullptr;           // state 動作綁定
    void (*send)(void* ctx, int chart, const char* event, const char* target) = nullptr; // 其他狀態圖 / 宿主
    void (*log)(void* ctx, int chart, const char* label, const char* expr) = nullptr;
    void (*on_exit)(void* ctx, int chart, const char* state_id) = nullptr;            // <onexit> 做完之後
    void (*on_transition)(void* ctx, int chart, const char* source_id, const char* event) = nullptr; // 轉移內容之前；eventless 時 event 是 nullptr
    void (*on_invoke)(void* ctx, int chart, const char* id, const char* type, const char* src) = nullptr; // type 沒寫 = "scxml"
    void (*on_cancel)(void* ctx, int chart, const char* id) = nullptr;
};

class Chart {
public:
    // 在 arena 中建立（Chart 是 trivial 型別，用零值記憶體即可）
    static Chart* create(Arena& arena) { return arena.make<Chart>(); }

    // 解析並建立狀態樹；失敗回傳 false，*error 為訊息
    bool load(const char* text, size_t len, Arena& arena, int chart_id, const Hooks& hooks, const char** error);

    void start();
    void post(const char* event);   // 只排入外部佇列
    // 動作的結果：在 hooks 裡叫，排進內部佇列，比已經在排隊的外部事件先處理，不會被前面的事件插隊。
    // 不在執行中時沒有人會來處理內部佇列，所以等同 post
    void raise(const char* event) { if (busy_) push(int_, int_head_, int_tail_, event); else post(event); }
    void process();                 // 處理外部佇列直到空
    void send(const char* event) { post(event); process(); }
    void cancel();                  // 被取消（<invoke> 的子圖）：由內到外離開每個 state，做完 <onexit>，之後不再收事件

    bool is(const char* state_id) const;
    bool running() const { return running_; }
    bool has_pending() const { return ext_head_ != ext_tail_; }
    const char* name() const { return name_; }
    int state_count() const { return nstates_; }
    const char* state_id(int i) const { return states_[i].id; }
    Mask configuration() const { return config_; }
    int parent(int i) const { return states_[i].parent; }
    bool is_atomic(int i) const { return states_[i].children == 0; }

private:
    enum Tag : uint8_t { Root, State, Parallel, Final };
    struct StateInfo {
        const char* id;
        const XmlElement* el;
        const char* initial_ids;   // initial 屬性（建立時暫存）
        const char* done_event;    // "done.state.<id>"
        Mask children, anc, desc, initial;
        int8_t parent;
        Tag tag;
        uint16_t t_first, t_count;
    };
    struct TransitionInfo {
        const XmlElement* el;
        const char* events;        // 原始 event 屬性（空白分隔），nullptr = eventless
        const char* cond;
        const char* target_ids;
        Mask targets;
        uint8_t source;
        uint8_t index;             // 在來源 state 中的序號
        bool internal;
    };

    struct InvokeInfo {
        const char *id, *type, *src;
        uint8_t state;
        bool active;
    };

    int build(const XmlElement* el, int parent, Tag tag);
    bool add_invoke(const XmlElement* el, int state, int nth);
    void start_invokes();
    void settle();
    void exit_state(int s);
    bool resolve(const char* ids, Mask& out);
    bool compound(int s) const { return (states_[s].tag == State || states_[s].tag == Root) && states_[s].children; }

    int select(const char* event, int* out);
    bool matches(const char* descriptors, const char* event) const;
    bool cond_ok(const char* cond);
    Mask exit_set(int t) const;
    int domain(int t) const;
    void microstep(const int* ts, int n);
    void macrostep();
    void enter_states(const int* ts, int n);
    void add_descendants(int s, Mask& enter, Mask& def);
    void add_ancestors(int s, int stop, Mask& enter, Mask& def);
    bool in_final(int s) const;
    void exec_block(const XmlElement* container);
    void number_exec(XmlElement* el, bool in_block);
    void exec(const XmlElement* e);
    void push(const char** q, int& head, int& tail, const char* ev);
    void error(const char* msg);
    void trace(Trace t, uint16_t a, uint16_t b, const char* text) {
        if (hooks_.trace) hooks_.trace(hooks_.ctx, id_, t, a, b, text);
    }

    StateInfo states_[kMaxStates];
    TransitionInfo trans_[kMaxTransitions];
    InvokeInfo invokes_[kMaxInvokes];
    const char* ext_[kQueueDepth];
    const char* int_[kQueueDepth];
    Hooks hooks_;
    Arena* arena_;
    const char* name_;
    const char* load_error_;
    const char* current_event_;
    Mask config_;
    int nstates_, ntrans_, ninvokes_;
    int nexec_;
    int ext_head_, ext_tail_, int_head_, int_tail_;
    int id_;
    bool running_;
    bool busy_;   // start、process 執行中
};

} // namespace zeton::scxml
