#include <zeton/scxml/chart.h>

namespace zeton::scxml {

namespace {
inline Mask bit(int i) { return Mask(1) << i; }
inline int lowest(Mask m) { return __builtin_ctzll(m); }
inline int highest(Mask m) { return 63 - __builtin_clzll(m); }

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
} // namespace

// ---------------- 建立 ----------------
bool Chart::load(const char* text, size_t len, Arena& arena, int chart_id, const Hooks& hooks, const char** error) {
    arena_ = &arena;
    hooks_ = hooks;
    id_ = chart_id;
    nstates_ = ntrans_ = 0;
    config_ = 0;
    ext_head_ = ext_tail_ = int_head_ = int_tail_ = 0;
    running_ = false;
    load_error_ = nullptr;

    const char* err = nullptr;
    XmlElement* root = parse_xml(text, len, arena, &err);
    if (!root) { if (error) *error = err; return false; }
    if (!str_eq(xml_local(root->tag), "scxml")) { if (error) *error = "root element is not <scxml>"; return false; }
    name_ = xml_attr(root, "name") ? xml_attr(root, "name") : "";

    if (build(root, -1, Root) < 0 || load_error_) { if (error) *error = load_error_; return false; }
    nexec_ = 0;
    number_exec(root, false);

    // 第二輪：解析目標、initial、祖先 / 子孫遮罩
    for (int i = 0; i < nstates_; ++i) {
        StateInfo& s = states_[i];
        s.anc = 0;
        for (int p = s.parent; p >= 0; p = states_[p].parent) s.anc |= bit(p);
    }
    for (int i = 0; i < nstates_; ++i)
        for (int j = 0; j < nstates_; ++j)
            if (states_[j].anc & bit(i)) states_[i].desc |= bit(j);
    for (int t = 0; t < ntrans_; ++t)
        if (trans_[t].target_ids && !resolve(trans_[t].target_ids, trans_[t].targets)) {
            if (error) *error = "transition target not found";
            return false;
        }
    for (int i = 0; i < nstates_; ++i) {
        StateInfo& s = states_[i];
        if (s.initial) continue; // 由 <initial> 設定
        if (s.initial_ids) {
            if (!resolve(s.initial_ids, s.initial)) { if (error) *error = "initial state not found"; return false; }
        } else if (s.children) {
            s.initial = bit(lowest(s.children));
        }
    }
    return true;
}

bool Chart::resolve(const char* ids, Mask& out) {
    out = 0;
    const char* p = ids;
    while (*p) {
        while (is_space(*p)) ++p;
        if (!*p) break;
        const char* s = p;
        while (*p && !is_space(*p)) ++p;
        size_t n = size_t(p - s);
        int found = -1;
        for (int i = 0; i < nstates_ && found < 0; ++i) {
            const char* id = states_[i].id;
            if (id && str_len(id) == n) {
                bool eq = true;
                for (size_t k = 0; k < n && eq; ++k) eq = id[k] == s[k];
                if (eq) found = i;
            }
        }
        if (found < 0) return false;
        out |= bit(found);
    }
    return out != 0;
}

int Chart::build(const XmlElement* el, int parent, Tag tag) {
    if (nstates_ >= kMaxStates) { load_error_ = "too many states (max 64)"; return -1; }
    int idx = nstates_++;
    StateInfo& s = states_[idx];
    s.el = el;
    s.parent = int8_t(parent);
    s.tag = tag;
    s.id = xml_attr(el, "id");
    s.initial_ids = xml_attr(el, "initial");
    if (s.id) {
        size_t n = str_len(s.id);
        char* d = static_cast<char*>(arena_->alloc(n + 12, 1));
        if (d) {
            const char* pre = "done.state.";
            size_t k = 0;
            for (; pre[k]; ++k) d[k] = pre[k];
            for (size_t j = 0; j < n; ++j) d[k + j] = s.id[j];
            d[k + n] = 0;
        }
        s.done_event = d;
    }
    if (parent >= 0) states_[parent].children |= bit(idx);

    // 先收這個 state 自己的轉移（保持連續），再遞迴子 state（文件前序編號）
    s.t_first = uint16_t(ntrans_);
    uint8_t order = 0;
    for (const XmlElement* c = el->first_child; c; c = c->next_sibling) {
        const char* t = xml_local(c->tag);
        const XmlElement* tr = nullptr;
        bool from_initial = false;
        if (str_eq(t, "transition")) tr = c;
        else if (str_eq(t, "initial")) {
            for (const XmlElement* x = c->first_child; x; x = x->next_sibling)
                if (str_eq(xml_local(x->tag), "transition")) { tr = x; from_initial = true; }
        } else if (str_eq(t, "history") || str_eq(t, "invoke")) {
            load_error_ = "<history>/<invoke> not supported";
            return -1;
        }
        if (!tr) continue;
        if (from_initial) {
            // <initial><transition target/>：只用來決定預設子狀態，不列入轉移表
            const char* ids = xml_attr(tr, "target");
            if (ids) s.initial_ids = ids;
            continue;
        }
        if (ntrans_ >= kMaxTransitions) { load_error_ = "too many transitions (max 128)"; return -1; }
        TransitionInfo& ti = trans_[ntrans_++];
        ti.el = tr;
        ti.events = xml_attr(tr, "event");
        ti.cond = xml_attr(tr, "cond");
        ti.target_ids = xml_attr(tr, "target");
        ti.source = uint8_t(idx);
        ti.index = order++;
        const char* type = xml_attr(tr, "type");
        ti.internal = type && str_eq(type, "internal");
    }
    states_[idx].t_count = uint16_t(ntrans_ - states_[idx].t_first);

    for (const XmlElement* c = el->first_child; c; c = c->next_sibling) {
        const char* t = xml_local(c->tag);
        Tag ct = str_eq(t, "state") ? State : str_eq(t, "parallel") ? Parallel : str_eq(t, "final") ? Final : Root;
        if (ct != Root && build(c, idx, ct) < 0) return -1;
    }
    return idx;
}

// ---------------- 執行 ----------------
void Chart::start() {
    running_ = true;
    config_ = 0;
    // 進入根的預設子狀態（等同 W3C 的初始轉移，domain = 根）
    Mask enter = 0, def = 0;
    for (Mask m = states_[0].initial; m; m &= m - 1) add_descendants(lowest(m), enter, def);
    for (Mask m = states_[0].initial; m; m &= m - 1) add_ancestors(lowest(m), 0, enter, def);
    current_event_ = nullptr;
    // 與 enter_states 相同的進入流程
    for (Mask m = enter; m; m &= m - 1) {
        int s = lowest(m);
        config_ |= bit(s);
        trace(Trace::Enter, uint16_t(s), 0, nullptr);
        if (hooks_.on_enter && states_[s].id) hooks_.on_enter(hooks_.ctx, id_, states_[s].id);
        for (const XmlElement* c = states_[s].el->first_child; c; c = c->next_sibling)
            if (str_eq(xml_local(c->tag), "onentry")) exec_block(c);
    }
    macrostep();
}

void Chart::push(const char** q, int& head, int& tail, const char* ev) {
    int next = (tail + 1) % kQueueDepth;
    if (next == head) { trace(Trace::Error, 0, 0, "event queue full"); return; }
    q[tail] = ev;
    tail = next;
}

void Chart::post(const char* event) { push(ext_, ext_head_, ext_tail_, event); }

void Chart::error(const char* msg) {
    trace(Trace::Error, 0, 0, msg);
    push(int_, int_head_, int_tail_, "error.execution");
}

void Chart::process() {
    while (running_ && ext_head_ != ext_tail_) {
        const char* ev = ext_[ext_head_];
        ext_head_ = (ext_head_ + 1) % kQueueDepth;
        current_event_ = ev;
        trace(Trace::Event, uint16_t(EventKind::External), 0, ev);
        int ts[kMaxStates];
        int n = select(ev, ts);
        if (n) microstep(ts, n);
        macrostep();
    }
}

void Chart::macrostep() {
    for (int guard = 0; running_; ++guard) {
        if (guard > 10000) { trace(Trace::Error, 0, 0, "macrostep did not converge"); return; }
        int ts[kMaxStates];
        int n = select(nullptr, ts);
        if (!n) {
            if (int_head_ == int_tail_) break;
            const char* ev = int_[int_head_];
            int_head_ = (int_head_ + 1) % kQueueDepth;
            current_event_ = ev;
            trace(Trace::Event, uint16_t(str_eq(ev, "error.execution") ? EventKind::Platform : EventKind::Internal), 0, ev);
            n = select(ev, ts);
        }
        if (n) microstep(ts, n);
    }
}

bool Chart::matches(const char* desc, const char* event) const {
    const char* p = desc;
    while (*p) {
        while (is_space(*p)) ++p;
        if (!*p) break;
        const char* s = p;
        while (*p && !is_space(*p)) ++p;
        const char* e = p;
        if (e - s >= 2 && e[-1] == '*' && e[-2] == '.') e -= 2; // "foo.*" → "foo"
        else if (e - s == 1 && *s == '*') return true;
        size_t n = size_t(e - s);
        bool prefix = true;
        for (size_t k = 0; k < n && prefix; ++k) prefix = event[k] == s[k];
        if (prefix && (event[n] == 0 || event[n] == '.')) return true;
    }
    return false;
}

// cond：In('id') / !In('id') / true / false
bool Chart::cond_ok(const char* c) {
    if (!c) return true;
    while (is_space(*c)) ++c;
    bool neg = false;
    if (*c == '!') { neg = true; ++c; while (is_space(*c)) ++c; }
    if (str_eq(c, "true")) return !neg;
    if (str_eq(c, "false")) return neg;
    if (c[0] == 'I' && c[1] == 'n' && c[2] == '(') {
        const char* p = c + 3;
        while (is_space(*p)) ++p;
        char q = *p;
        if (q == '\'' || q == '"') {
            const char* s = ++p;
            while (*p && *p != q) ++p;
            size_t n = size_t(p - s);
            for (Mask m = config_; m; m &= m - 1) {
                const char* id = states_[lowest(m)].id;
                if (id && str_len(id) == n) {
                    bool eq = true;
                    for (size_t k = 0; k < n && eq; ++k) eq = id[k] == s[k];
                    if (eq) return !neg;
                }
            }
            return neg;
        }
    }
    error("unsupported cond expression");
    return false;
}

int Chart::select(const char* event, int* out) {
    int n = 0;
    for (Mask atoms = config_; atoms; atoms &= atoms - 1) {
        int s = lowest(atoms);
        if (states_[s].children) continue; // 只從原子狀態開始
        bool done = false;
        for (int st = s; st >= 0 && !done; st = states_[st].parent) {
            for (int k = 0; k < states_[st].t_count && !done; ++k) {
                int t = states_[st].t_first + k;
                const TransitionInfo& ti = trans_[t];
                bool ev_ok = event ? (ti.events && matches(ti.events, event)) : !ti.events;
                if (ev_ok && cond_ok(ti.cond)) {
                    bool dup = false;
                    for (int j = 0; j < n; ++j) dup |= out[j] == t;
                    if (!dup) out[n++] = t;
                    done = true;
                }
            }
        }
    }
    // 移除衝突的轉移（W3C removeConflictingTransitions）
    int filtered[kMaxStates];
    int fn = 0;
    for (int i = 0; i < n; ++i) {
        int t1 = out[i];
        bool preempted = false;
        Mask x1 = exit_set(t1);
        int keep[kMaxStates];
        int kn = 0;
        for (int j = 0; j < fn; ++j) {
            int t2 = filtered[j];
            if (!preempted && (x1 & exit_set(t2))) {
                if (states_[trans_[t1].source].anc & bit(trans_[t2].source)) continue; // t1 來源是 t2 來源的子孫 → 移除 t2
                preempted = true;
            }
            keep[kn++] = t2;
        }
        if (!preempted) {
            for (int j = 0; j < kn; ++j) filtered[j] = keep[j];
            fn = kn;
            filtered[fn++] = t1;
        }
    }
    for (int i = 0; i < fn; ++i) out[i] = filtered[i];
    return fn;
}

int Chart::domain(int t) const {
    const TransitionInfo& ti = trans_[t];
    int src = ti.source;
    if (ti.internal && compound(src) && !(ti.targets & ~states_[src].desc)) return src;
    // LCCA(source, targets)：來源的祖先（近到遠）中第一個 compound / 根，且包含所有目標
    for (int a = states_[src].parent; a >= 0; a = states_[a].parent)
        if ((compound(a) || a == 0) && !(ti.targets & ~states_[a].desc)) return a;
    return 0;
}

Mask Chart::exit_set(int t) const {
    if (!trans_[t].targets) return 0;
    return config_ & states_[domain(t)].desc;
}

void Chart::microstep(const int* ts, int n) {
    for (int i = 0; i < n; ++i) trace(Trace::Transition, trans_[ts[i]].source, trans_[ts[i]].index, current_event_);
    // 離開：依文件反序
    Mask exits = 0;
    for (int i = 0; i < n; ++i) exits |= exit_set(ts[i]);
    while (exits) {
        int s = highest(exits);
        exits &= ~bit(s);
        for (const XmlElement* c = states_[s].el->first_child; c; c = c->next_sibling)
            if (str_eq(xml_local(c->tag), "onexit")) exec_block(c);
        config_ &= ~bit(s);
        trace(Trace::Exit, uint16_t(s), 0, nullptr);
    }
    for (int i = 0; i < n; ++i) exec_block(trans_[ts[i]].el);
    enter_states(ts, n);
}

void Chart::enter_states(const int* ts, int n) {
    Mask enter = 0, def = 0;
    for (int i = 0; i < n; ++i) {
        const TransitionInfo& ti = trans_[ts[i]];
        for (Mask m = ti.targets; m; m &= m - 1) add_descendants(lowest(m), enter, def);
        int anc = ti.targets ? domain(ts[i]) : -1;
        if (anc >= 0)
            for (Mask m = ti.targets; m; m &= m - 1) add_ancestors(lowest(m), anc, enter, def);
    }
    for (Mask m = enter; m; m &= m - 1) {
        int s = lowest(m); // 文件順序
        config_ |= bit(s);
        trace(Trace::Enter, uint16_t(s), 0, nullptr);
        if (hooks_.on_enter && states_[s].id) hooks_.on_enter(hooks_.ctx, id_, states_[s].id);
        for (const XmlElement* c = states_[s].el->first_child; c; c = c->next_sibling)
            if (str_eq(xml_local(c->tag), "onentry")) exec_block(c);
        if (states_[s].tag == Final) {
            int p = states_[s].parent;
            if (p == 0) { running_ = false; continue; }
            if (states_[p].done_event) push(int_, int_head_, int_tail_, states_[p].done_event);
            int gp = states_[p].parent;
            if (gp >= 0 && states_[gp].tag == Parallel) {
                bool all = true;
                for (Mask c = states_[gp].children; c && all; c &= c - 1) all = in_final(lowest(c));
                if (all && states_[gp].done_event) push(int_, int_head_, int_tail_, states_[gp].done_event);
            }
        }
    }
}

void Chart::add_descendants(int s, Mask& enter, Mask& def) {
    enter |= bit(s);
    if (compound(s)) {
        def |= bit(s);
        for (Mask m = states_[s].initial; m; m &= m - 1) add_descendants(lowest(m), enter, def);
        for (Mask m = states_[s].initial; m; m &= m - 1) add_ancestors(lowest(m), s, enter, def);
    } else if (states_[s].tag == Parallel) {
        for (Mask m = states_[s].children; m; m &= m - 1) {
            int c = lowest(m);
            if (!(enter & (states_[c].desc | bit(c)))) add_descendants(c, enter, def);
        }
    }
}

void Chart::add_ancestors(int s, int stop, Mask& enter, Mask& def) {
    for (int a = states_[s].parent; a >= 0 && a != stop; a = states_[a].parent) {
        enter |= bit(a);
        if (states_[a].tag == Parallel)
            for (Mask m = states_[a].children; m; m &= m - 1) {
                int c = lowest(m);
                if (!(enter & (states_[c].desc | bit(c)))) add_descendants(c, enter, def);
            }
    }
}

bool Chart::in_final(int s) const {
    if (compound(s)) {
        for (Mask m = states_[s].children; m; m &= m - 1) {
            int c = lowest(m);
            if (states_[c].tag == Final && (config_ & bit(c))) return true;
        }
        return false;
    }
    if (states_[s].tag == Parallel) {
        for (Mask m = states_[s].children; m; m &= m - 1)
            if (!in_final(lowest(m))) return false;
        return true;
    }
    return false;
}

// ---------------- 可執行內容 ----------------
// 可執行元素依文件順序編號（從 0 開始），規則與 JS 直譯器的 tagExec 一致，模擬器才對得回同一個元素：
//   <state>/<parallel>/<final>/<initial>/<scxml> 底下的 <onentry> <onexit> <transition> 是區塊；
//   區塊裡的每個子元素一個編號（<elseif> <else> <param> <content> 除外），<if>／<foreach> 的子元素接著往下編
void Chart::number_exec(XmlElement* el, bool in_block) {
    for (XmlElement* c = el->first_child; c; c = c->next_sibling) {
        const char* n = xml_local(c->tag);
        if (in_block) {
            if (str_eq(n, "elseif") || str_eq(n, "else") || str_eq(n, "param") || str_eq(n, "content")) continue;
            c->exec_id = uint16_t(++nexec_);
            if (str_eq(n, "if") || str_eq(n, "foreach")) number_exec(c, true);
        } else if (str_eq(n, "onentry") || str_eq(n, "onexit") || str_eq(n, "transition")) {
            number_exec(c, true);
        } else if (str_eq(n, "state") || str_eq(n, "parallel") || str_eq(n, "final") || str_eq(n, "initial")) {
            number_exec(c, false);
        }
    }
}

void Chart::exec_block(const XmlElement* container) {
    for (const XmlElement* e = container ? container->first_child : nullptr; e; e = e->next_sibling) exec(e);
}

void Chart::exec(const XmlElement* e) {
    const char* t = xml_local(e->tag);
    if (e->exec_id) trace(Trace::Exec, uint16_t(e->exec_id - 1), 0, nullptr); // 執行之前：模擬器可以在這裡停住 CPU
    if (str_eq(t, "raise")) {
        const char* ev = xml_attr(e, "event");
        if (ev) push(int_, int_head_, int_tail_, ev);
    } else if (str_eq(t, "send")) {
        const char* ev = xml_attr(e, "event");
        const char* target = xml_attr(e, "target");
        if (!ev) { error("<send> without event (eventexpr not supported)"); return; }
        if (!target) push(ext_, ext_head_, ext_tail_, ev);
        else if (str_eq(target, "#_internal")) push(int_, int_head_, int_tail_, ev);
        else if (hooks_.send) hooks_.send(hooks_.ctx, id_, ev, target);
    } else if (str_eq(t, "log")) {
        if (hooks_.log) hooks_.log(hooks_.ctx, id_, xml_attr(e, "label"), xml_attr(e, "expr"));
    } else if (str_eq(t, "if")) {
        bool taken = cond_ok(xml_attr(e, "cond"));
        bool done = taken;
        for (const XmlElement* c = e->first_child; c; c = c->next_sibling) {
            const char* n = xml_local(c->tag);
            if (str_eq(n, "elseif")) { taken = !done && cond_ok(xml_attr(c, "cond")); done |= taken; continue; }
            if (str_eq(n, "else")) { taken = !done; done = true; continue; }
            if (taken) exec(c);
        }
    } else if (str_eq(t, "param") || str_eq(t, "content")) {
        // 由 <send> 處理（目前不傳資料）
    } else {
        error("unsupported executable content");
    }
}

bool Chart::is(const char* state_id) const {
    for (Mask m = config_; m; m &= m - 1) {
        const char* id = states_[lowest(m)].id;
        if (id && str_eq(id, state_id)) return true;
    }
    return false;
}

} // namespace zeton::scxml
