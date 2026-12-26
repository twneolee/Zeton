// Zeton libs/scxml — 共用的直譯器（設計 §10.7）
//
// 直譯器只有 z-init 帶一份（libscxml.img），映射進每支服務的同一個位址，唯讀、可執行。
// 服務不連結直譯器，經映像開頭的這張表呼叫；狀態全部在服務自己的 Arena 裡。
// 只在表的尾端加函式算相容。改了順序、Hooks、Arena、XmlElement 的結構：kApiVersion 加一。
#pragma once
#include <zeton/scxml/chart.h>

namespace zeton::scxml {

constexpr uint64_t kSharedBase = 0x3F00000000ull, kSharedSize = 0x200000; // 服務自己的程式不准用這一段
constexpr uint64_t kApiMagic = 0x4950414C4D584353ull;                     // "SCXMLAPI"
constexpr uint32_t kApiVersion = 1;

struct Api {
    uint64_t magic;
    uint32_t version, functions;
    Chart* (*create)(Arena* arena);
    bool (*load)(Chart* c, const char* text, size_t len, Arena* arena, int chart_id, const Hooks* hooks, const char** error);
    void (*start)(Chart* c);
    void (*post)(Chart* c, const char* event);   // 只存指標：處理完以前字串要留著
    void (*process)(Chart* c);
    bool (*is)(const Chart* c, const char* state_id);
    bool (*running)(const Chart* c);
    const char* (*name)(const Chart* c);
    int (*state_count)(const Chart* c);
    const char* (*state_id)(const Chart* c, int i);
    Mask (*configuration)(const Chart* c);
    bool (*is_atomic)(const Chart* c, int i);
    XmlElement* (*parse_xml)(const char* src, size_t len, Arena* arena, const char** error);
    const char* (*xml_attr)(const XmlElement* e, const char* name);
    const char* (*xml_local)(const char* tag);
    void (*raise)(Chart* c, const char* event);  // 動作的結果（內部佇列，見 Chart::raise）；字串一樣要留著
    void (*cancel)(Chart* c);                    // 子圖被取消：做完 <onexit> 才算結束
    int (*parent)(const Chart* c, int i);        // 包著它的那一個；-1 = 最外面
};

inline const Api& api() { return *reinterpret_cast<const Api*>(kSharedBase); }

} // namespace zeton::scxml
