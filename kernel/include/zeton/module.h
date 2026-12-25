// Zeton — 核心自己的狀態圖（libs/scxml 直譯器執行）。只有 kernel.scxml；其他的圖都在使用者空間的服務裡
//
// 進入 state 時呼叫那張圖的 class 裡同名的函式（zeton/state_action.h）。這裡只是工具：要送什麼 event 由叫它的人決定。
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
    uint32_t endpoint;
    State state;
};

void load_all(const BootInfo& bi);     // 解析所有 *.scxml 開機模組並登記到 trace 裝置（不輸出日誌）
const char* kernel_chart_problem();   // 用了內建的 kernel.scxml：為什麼。nullptr = 用開機檔的那份
scxml::Chart* chart(const char* name); // 依模組名稱找狀態圖
void start_all();                      // 啟動 kernel 以外的所有狀態圖，處理到穩定，印出狀態
void run_pending();                    // 處理所有狀態圖的外部佇列（含跨模組 <send>）直到穩定

uint32_t count();
const Descriptor* get(uint32_t index);
int find_index(const char* name);      // 找不到回傳 -1
bool post(const char* name, const char* event); // 送事件給模組（只排入佇列，由 run_pending 處理）

// 用新的 SCXML 原文取代模組的狀態圖並從初始狀態重新啟動；原文必須在 reload 之後仍然有效。
// 載入失敗時保留舊的狀態圖、回傳 false。
bool reload(uint32_t index, const char* new_scxml, uint64_t size, const char** error = nullptr);

void print_all();                       // 印出每個模組目前的 state

} // namespace zeton::module
