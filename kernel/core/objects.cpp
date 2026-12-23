// Zeton — 各種核心物件的建立與銷毀（說明見 zeton/objects.h）
#include <zeton/aspace.h>
#include <zeton/objects.h>
#include <zeton/thread.h>

namespace zeton::objects {
using abi::Type;

bool can_create(Type t, uint64_t count) { return t != Type::AddressSpace || aspace::can_create(count); }
void created(cap::CapSlot* s) {
    if (s->type == Type::AddressSpace) aspace::create(s);
    if (s->type == Type::Thread) thread::created(s);
}
void removed(const cap::CapSlot& c) { aspace::removed(c); }
void destroyed(const cap::CapSlot& c) {
    if (c.type == Type::AddressSpace) aspace::destroy(c);
    if (c.type == Type::Thread) thread::destroyed(reinterpret_cast<Thread*>(c.object));
}
} // namespace zeton::objects
