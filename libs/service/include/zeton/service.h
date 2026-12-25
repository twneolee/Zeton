// Zeton libs/service — 寫一支服務只要三樣東西：一張狀態圖、每個 state 要做的事、main。
//
//   ZT_CHART("z-npud.scxml")                              // 放進執行檔；第一張是主圖，其他的給 <invoke type="scxml">
//   class npud {                                          // 一張圖一個 class 一個檔案
//       Queue queue;                                      // 這張圖自己的資料
//     public:
//       ZT_ENTER(npud, inferencing) { queue.start(); }    // 進入 state，在 <onentry> 之前
//       ZT_EXIT(npud, inferencing) { queue.stop(); }      // 離開 state，在 <onexit> 之後
//       ZT_ON(npud, idle, tensor_ready) { … }             // 走從 idle 出發、事件是 tensor.ready 的轉移
//   };
//   int main() { return zt::run<npud>(); }                // 建一個 npud，等事件、推動狀態圖，不會回來
//
// class 名稱是圖名去掉 z-、「-」寫成「_」。事件名稱的「.」「-」也寫成「_」。細節見 zeton/state_action.h。
// 往來的服務（services.xml 的 <send>，兩個方向都算）起來或死掉時，會收到 peer.up.<名稱>、peer.down.<名稱>。
// 直譯器不在這支程式裡，用 z-init 給的那一份（zeton/scxml/api.h）。
#pragma once
#include <stdint.h>
#include <zeton/state_action.h>

extern "C" int main(); // freestanding 時編譯器不認得 main

namespace zt {
int run(void* self);
template <class T> T& self() { static constinit T one{}; return one; } // 主圖的那個物件
template <class T> int run() { return run(&self<T>()); }
// 在主圖某個 state 的進入動作裡叫：過 ms 毫秒還在這個 state，就給主圖一個 timeout。離開這個 state 就取消
void timeout(uint32_t ms);
void poll(void (*fn)(), uint32_t ms); // 每次醒來、而且至少每 ms 毫秒叫一次 fn（不經過狀態圖）。給要一直看東西的服務；main 裡先設好再 run
// 給自己的主圖一個事件（字串會抄走）。在它的動作裡叫：這是動作的結果，走內部佇列，比外面送來、還在排隊的先處理。
// 在子圖的動作裡叫，是給那張子圖的；其他時候（poll）是主圖的外部事件
void post(const char* event);
bool send_parent(const char* event); // 給用 <invoke> 叫起我的那一方
void log(const char* text);
void progress(uint64_t n);            // 告訴 z-init 做到哪裡（Status::progress）
uint32_t id();                       // 自己是第幾支服務
uint64_t clock_hz();                 // sys::now() 一秒走多少
const char* event();                 // 正在處理的事件
// 直接送給別的服務（圖上寫 <send event="…" target="#z-…"/> 也一樣），services.xml 要有 <send to="…"/>。
// 不等對方；false = 清單上沒有這條、對方來不及收（滿了），或名稱是 done、error、peer 這類結果（只有自己和框架能送）
bool send(const char* service, const char* event, uint64_t data = 0);
const char* from();                  // 正在處理的事件是哪支服務直接送來的（z-init 蓋的，假冒不了）；"" = 不是別人送的
uint64_t data();                     // 它附帶的數字
void with(uint64_t data);            // 這一步裡，圖上的 <send> 改成附帶這個；沒說就是把正在處理的事件的 data() 轉送出去

bool up(const char* service);         // 往來的那支服務現在在不在
inline bool same(const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }

// ---- 一張圖同時跑好幾份（z-target 每支服務一份）。第幾份：0 是主圖，1 起是這裡開的和 <invoke> 叫起的 ----
int open(const char* file, void* self);          // self = 那張圖的 class 的物件。-1 = 沒有空位，或讀不懂
void close(int session);                         // 先做完 <onexit>
void post_to(int session, const char* event);    // 外部事件
bool in(int session, const char* state);
int acting();                                    // 正在執行第幾份的動作；-1 = 不在動作裡

// z-init 送來的事件先給 fn 看，回 true 就不給主圖了
void on_message(bool (*fn)(const char* event, uint64_t data));
// 圖上自訂的對象（<send target="#_target">）：框架不認得的交給 fn。Failed：圖會收到 error.communication
enum class Sent : uint8_t { NotMine, Ok, Failed };
void on_send(Sent (*fn)(int from, const char* target, const char* event));
// 圖上 <send target="#z-init">：screen.* 給 z-screen、fix.* 給 z-fix。只有 services.xml 有寫 <need> 的才算數
bool to_init(const char* event, uint64_t data);  // 只有負責除錯的那支：叫 z-init 對服務做事
} // namespace zt
