// NovaOS — 開機期 kernel 堆積（線性配置，不釋放）。頁框配置器完成後改由它提供頁。
#pragma once
#include <nova/scxml/arena.h>

namespace nova::kheap {

scxml::Arena& arena();

} // namespace nova::kheap
