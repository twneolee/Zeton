// Zeton — 圖名、事件名和程式裡的識別字怎麼對應（服務、z-init、tools/scxml-check 共用）
#pragma once
namespace zeton::names {
// z-gfx → gfx、z-tensor-pool → tensor_pool
constexpr bool same_module(const char* ident, const char* chart) {
    if (chart[0] == 'z' && chart[1] == '-') chart += 2;
    for (; *chart; ++chart, ++ident)
        if (*ident != (*chart == '-' ? '_' : *chart)) return false;
    return !*ident;
}
// tensor.ready → tensor_ready
constexpr bool same_event(const char* ident, const char* event) {
    for (; *event; ++event, ++ident)
        if (*ident != (*event == '.' || *event == '-' ? '_' : *event)) return false;
    return !*ident;
}
} // namespace zeton::names
