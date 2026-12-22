#include <zeton/scxml/xml.h>

namespace zeton::scxml {

bool str_eq(const char* a, const char* b) {
    if (!a || !b) return a == b;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

size_t str_len(const char* s) {
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

namespace {

bool starts(const char* p, const char* end, const char* lit) {
    for (; *lit; ++lit, ++p)
        if (p >= end || *p != *lit) return false;
    return true;
}

const char* find(const char* p, const char* end, const char* lit) {
    for (; p < end; ++p)
        if (starts(p, end, lit)) return p;
    return nullptr;
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool is_name(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ':' ||
           c == '-' || c == '.';
}

// 解碼實體後複製到 arena
char* decode(const char* s, const char* e, Arena& a) {
    char* out = static_cast<char*>(a.alloc(size_t(e - s) + 1, 1));
    if (!out) return nullptr;
    size_t n = 0;
    while (s < e) {
        if (*s == '&') {
            const char* semi = s;
            while (semi < e && *semi != ';') ++semi;
            if (semi < e) {
                const char* name = s + 1;
                size_t len = size_t(semi - name);
                char c = 0;
                if (len == 2 && name[0] == 'l' && name[1] == 't') c = '<';
                else if (len == 2 && name[0] == 'g' && name[1] == 't') c = '>';
                else if (len == 3 && name[0] == 'a' && name[1] == 'm' && name[2] == 'p') c = '&';
                else if (len == 4 && starts(name, semi, "quot")) c = '"';
                else if (len == 4 && starts(name, semi, "apos")) c = '\'';
                else if (len > 1 && name[0] == '#') {
                    unsigned v = 0;
                    bool hex = name[1] == 'x';
                    for (const char* q = name + (hex ? 2 : 1); q < semi; ++q) {
                        char d = *q;
                        v = v * (hex ? 16 : 10) +
                            unsigned(d >= '0' && d <= '9' ? d - '0' : d >= 'a' && d <= 'f' ? d - 'a' + 10 : d - 'A' + 10);
                    }
                    c = v < 128 ? char(v) : '?';
                }
                if (c) { out[n++] = c; s = semi + 1; continue; }
            }
        }
        out[n++] = *s++;
    }
    out[n] = 0;
    return out;
}

} // namespace

XmlElement* parse_xml(const char* src, size_t len, Arena& arena, const char** error) {
    const char* p = src;
    const char* end = src + len;
    constexpr int kMaxDepth = 32;
    XmlElement* stack[kMaxDepth];
    XmlElement* last_child[kMaxDepth];
    int depth = 0;
    XmlElement* root = nullptr;
    auto fail = [&](const char* m) -> XmlElement* { if (error) *error = m; return nullptr; };
    auto oom = [&]() { return fail("out of memory"); };

    while (p < end) {
        if (starts(p, end, "<!--")) {
            const char* e = find(p + 4, end, "-->");
            if (!e) return fail("unterminated comment");
            p = e + 3;
        } else if (starts(p, end, "<![CDATA[")) {
            const char* e = find(p + 9, end, "]]>");
            if (!e) return fail("unterminated CDATA");
            if (depth && !stack[depth - 1]->text) stack[depth - 1]->text = arena.copy(p + 9, size_t(e - p - 9));
            p = e + 3;
        } else if (starts(p, end, "<?") || starts(p, end, "<!")) {
            const char* e = find(p, end, ">");
            if (!e) return fail("unterminated declaration");
            p = e + 1;
        } else if (starts(p, end, "</")) {
            const char* e = find(p, end, ">");
            if (!e || depth == 0) return fail("unexpected end tag");
            const char* n = p + 2;
            const char* ne = e;
            while (ne > n && is_space(ne[-1])) --ne;
            const char* tag = stack[depth - 1]->tag;
            size_t tl = str_len(tag);
            if (size_t(ne - n) != tl || !starts(n, ne, tag)) return fail("mismatched end tag");
            --depth;
            p = e + 1;
        } else if (*p == '<') {
            ++p;
            const char* n = p;
            while (p < end && is_name(*p)) ++p;
            if (p == n) return fail("invalid tag name");
            XmlElement* el = arena.make<XmlElement>();
            if (!el || !(el->tag = arena.copy(n, size_t(p - n)))) return oom();
            XmlAttr* last_attr = nullptr;
            bool self_close = false;
            for (;;) {
                while (p < end && is_space(*p)) ++p;
                if (p >= end) return fail("unterminated tag");
                if (starts(p, end, "/>")) { p += 2; self_close = true; break; }
                if (*p == '>') { ++p; break; }
                const char* an = p;
                while (p < end && is_name(*p)) ++p;
                const char* ae = p;
                while (p < end && is_space(*p)) ++p;
                if (an == ae || p >= end || *p != '=') return fail("bad attribute");
                ++p;
                while (p < end && is_space(*p)) ++p;
                if (p >= end || (*p != '"' && *p != '\'')) return fail("attribute value must be quoted");
                char q = *p++;
                const char* vs = p;
                while (p < end && *p != q) ++p;
                if (p >= end) return fail("unterminated attribute value");
                XmlAttr* a = arena.make<XmlAttr>();
                if (!a || !(a->name = arena.copy(an, size_t(ae - an))) || !(a->value = decode(vs, p, arena))) return oom();
                ++p;
                if (last_attr) last_attr->next = a; else el->attrs = a;
                last_attr = a;
            }
            if (depth == 0) {
                if (root) return fail("multiple root elements");
                root = el;
            } else {
                XmlElement* parent = stack[depth - 1];
                if (last_child[depth - 1]) last_child[depth - 1]->next_sibling = el;
                else parent->first_child = el;
                last_child[depth - 1] = el;
            }
            if (!self_close) {
                if (depth >= kMaxDepth) return fail("nesting too deep");
                stack[depth] = el;
                last_child[depth] = nullptr;
                ++depth;
            }
        } else {
            const char* s = p;
            while (p < end && *p != '<') ++p;
            const char* t = s;
            while (t < p && is_space(*t)) ++t;
            if (t < p && depth && !stack[depth - 1]->text) {
                const char* te = p;
                while (te > t && is_space(te[-1])) --te;
                if (!(stack[depth - 1]->text = decode(t, te, arena))) return oom();
            }
        }
    }
    if (depth) return fail("unclosed element");
    if (!root) return fail("no root element");
    return root;
}

const char* xml_attr(const XmlElement* e, const char* name) {
    for (XmlAttr* a = e ? e->attrs : nullptr; a; a = a->next)
        if (str_eq(a->name, name)) return a->value;
    return nullptr;
}

const char* xml_local(const char* tag) {
    const char* l = tag;
    for (const char* p = tag; *p; ++p)
        if (*p == ':') l = p + 1;
    return l;
}

} // namespace zeton::scxml
