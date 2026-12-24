// Zeton — 模組管理（kernel 負責啟動所有模組）
//
// 每個模組 = 一份 SCXML 狀態圖（由 libs/scxml 直譯器執行）+ IPC 端點（之後加上可執行映像）。
// 修改 .scxml 後重新載入即可改變行為，不需重新編譯 kernel。
// 狀態圖之間的 <send target="#模組名"> 由這裡轉送；進入 state 時呼叫那張圖的 class 裡同名的函式（zeton/state_action.h）。
// 這裡只是工具：要送什麼 event 由叫它的人決定（bdm.cpp、supervisor.cpp）。
// AI supervisor（ai/yang、yin、taiji）透過同樣機制監看模組，發現故障時卸載、修正並重新載入。
#pragma once
#include <zeton/boot_info.h>
#include <zeton/scxml/chart.h>

namespace zeton::module {

enum class State : uint8_t { Loaded, Running, Faulted, Reloading, Stopped };

struct Descriptor {
    char name[48];               // <scxml name="..."> 或檔名
    const char* scxml;           // 狀態圖原文（指向開機模組記憶體）
    uint64_t scxml_size;
    scxml::Chart* chart;         // nullptr = 載入失敗
    const char* load_error;
    const char* good_scxml;      // 最後一份成功載入的原文（supervisor 修復時用）
    uint64_t good_size;
    uint32_t endpoint;
    State state;
    uint32_t fault_count;
    bool frozen;                 // 動作執行到一半故障：狀態圖停在那裡，重新載入才會再動
};

// 圖的物件（class kernel、class gfx…），執行動作時當 self。用 ZT_OBJECT 登記。
// 不用全域建構子：.init_array 是可寫的 section，放進 .rodata 會讓後面的東西排錯位置
struct Object {
    const char* module;
    void* self;
};
#define ZT_OBJECT(mod, object) [[gnu::section("zt_objects"), gnu::used, gnu::retain]] static constinit const zeton::module::Object ZT_C(zt_object_, mod) = {#mod, &object};

void load_all(const BootInfo& bi);     // 解析所有 *.scxml 開機模組並登記到 trace 裝置（不輸出日誌）
const char* kernel_chart_problem();   // 用了內建的 kernel.scxml：為什麼。nullptr = 用開機檔的那份
scxml::Chart* chart(const char* name); // 依模組名稱找狀態圖
void start_all();                      // 啟動 kernel 以外的所有狀態圖，處理到穩定，印出狀態
void run_pending();                    // 處理所有狀態圖的外部佇列（含跨模組 <send>）直到穩定

uint32_t count();
const Descriptor* get(uint32_t index);
int find_index(const char* name);      // 找不到回傳 -1
bool post(const char* name, const char* event); // 送事件給模組（只排入佇列，由 run_pending 處理）

// 自我修復流程（AI supervisor 呼叫）
void report_fault(uint32_t index, const char* reason);
// 用新的 SCXML 原文取代模組的狀態圖並從初始狀態重新啟動；原文必須在 reload 之後仍然有效。
// 載入失敗時保留舊的狀態圖、回傳 false。成功的原文成為新的「最後一份正常版本」。
bool reload(uint32_t index, const char* new_scxml, uint64_t size, const char** error = nullptr);
bool restore(uint32_t index);           // 重新載入最後一份正常版本

void print_all();                       // 印出每個模組目前的 state

} // namespace zeton::module
