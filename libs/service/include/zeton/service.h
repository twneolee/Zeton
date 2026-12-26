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
#include <zeton/fill.h>
#include <zeton/rpc.h>
#include <zeton/service_abi.h>
#include <zeton/state_action.h>

extern "C" int main(); // freestanding 時編譯器不認得 main

namespace zt {
int run(void* self);
template <class T> T& self() { static constinit T one{}; return one; } // 主圖的那個物件
template <class T> int run() { fills<T>(); return run(&self<T>()); }
// 在某個 state 的動作裡叫：過 ms 毫秒還在這個 state，就給這張圖一個 timeout。離開這個 state 就取消。每一份圖各算各的
void timeout(uint32_t ms);
void poll(void (*fn)(), uint32_t ms); // 每次醒來、而且至少每 ms 毫秒叫一次 fn（不經過狀態圖）。給要一直看東西的服務；main 裡先設好再 run
// 給自己的主圖一個事件（字串會抄走）。在它的動作裡叫：這是動作的結果，走內部佇列，比外面送來、還在排隊的先處理。
// 在子圖的動作裡叫，是給那張子圖的；其他時候（poll）是主圖的外部事件
void post(const char* event);
bool send_parent(const char* event, const zeton::svc::Body& body = {}); // 給用 <invoke> 叫起我的那一方
void log(const char* text);
void progress(uint64_t n);            // 告訴 z-init 做到哪裡（Status::progress）
uint32_t id();                       // 自己的服務編號：從 1 算起，0 是「沒說」。event 裡的 service 也是這個號碼
uint64_t clock_hz();                 // sys::now() 一秒走多少
uint32_t generation();               // 第幾次啟動
const char* event();                 // 正在處理的事件
// 直接送給別的服務（圖上寫 <send event="…" target="#z-…"/> 也一樣），services.xml 要有 <send to="…"/>。
// 不等對方；false = 清單上沒有這條、對方來不及收（滿了），或名稱是 done、error、peer 這類結果（只有自己和框架能送）
//   zt::send("z-fsd", msg::disk::ready{.disk = 1, .times = 3});     有哪些 event、帶什麼：zeton/msg/*.proto
bool send(const char* service, const char* event, const zeton::svc::Body& body);
template <class M> bool send(const char* service, const M& m) { return send(service, M::kName, zeton::svc::pack(m)); }
const char* from();                  // 正在處理的事件是哪支服務直接送來的（z-init 蓋的，假冒不了）；"" = 不是別人送的
const zeton::svc::Body& body();      // 它的內容
inline bool same(const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }
// 正在處理的事件帶的：const auto m = zt::get<msg::disk::ready>()。不是這個事件、或對方沒說的欄位，都是 0
template <class M> M get() { return same(event(), M::kName) ? zeton::svc::unpack<M>(body()) : M{}; }
// 圖上的 <send> 帶什麼，寫在 class 的 fill()（zeton/fill.h）；轉送也是：fill(msg::x& m) { m = zt::get<msg::x>(); }

bool up(const char* service);         // 往來的那支服務現在在不在

// ---- 一張圖同時跑好幾份（z-target 每支服務一份）。第幾份：0 是主圖，1 起是這裡開的和 <invoke> 叫起的 ----
// key：這一份的號碼。收到的 event 有 key 欄位（zeton/msg/*.proto）時，交給號碼相同的那幾份，主圖不會收到；一份都沒有才給主圖。-1 = 沒有號碼
// peer：這一份照顧的那支服務（圖上的 #_peer）。它送來的 event、它的 peer.up／peer.down 只給這一份，主圖不會收到
int open(const char* file, void* self, int64_t key, const char* peer); // self = 那張圖的 class 的物件。回傳 -1 = 沒有空位，或讀不懂
template <class T> int open(const char* file, T* self, int64_t key = -1, const char* peer = nullptr) { fills<T>(); return open(file, static_cast<void*>(self), key, peer); }
void close(int session);                         // 先做完 <onexit>
void post_to(int session, const char* event);    // 外部事件
bool in(int session, const char* state);
int acting();                                    // 正在執行第幾份的動作；-1 = 不在動作裡

// ---- 終端機：services.xml 寫 <send to="z-shell" as="terminal"/> 的是送字的那支，圖上的 #_terminal 就是 z-shell ----
struct Terminal { const char* peer; zeton::svc::Term* page; }; // page = nullptr：沒有
Terminal terminal();                             // 接我的終端機的那支
Terminal terminal(int n);                        // 由我接的第 n 個終端機
bool has_pane();                                 // 有螢幕下半的文字頁（<need pane>，而且有畫面）：在 svc::kPaneVa
void wake(const char* peer);                     // 叫醒它（共用頁裡放了東西）
// ---- 請 z-init 做（<manage>）。結果的字在 text，下一次呼叫就會蓋掉 ----
struct Managed { zeton::svc::ManageResult result; uint64_t value; const char* text; uint32_t size; };
Managed manage(zeton::svc::ManageOp op, const char* arg, uint64_t number = 0, bool check_only = false);

// ---- 請求和回覆（zeton/rpc/*.proto，services.xml 的 <call to="…"/>）：只能由上往下叫 ----
//   rpc::blkd::transfer_reply a;
//   if (zt::call<rpc::blkd::read>("z-blkd", {.times = 3, .count = 8, .sector = 0}, a) == zt::Called::Ok) … zt::call_data("z-blkd") …
// 會等到對方回覆。Absent：對方現在不在（沒有等）；Aborted：做到一半它當掉或被重啟了，做了沒有不知道；Refused：它不認得這個請求
enum class Called : uint8_t { Ok, Absent, Aborted, Refused };
Called call(const char* service, uint32_t number, const void* request, uint32_t size, void* reply, uint32_t room);
template <class R> Called call(const char* service, const typename R::Request& request, typename R::Reply& reply) {
    reply = {};
    const Called r = call(service, R::kNumber, &request, R::Request::kSize, &reply, R::Reply::kSize);
    reply.tidy();
    return r;
}
uint8_t* call_data(const char* service);         // 和它共用的資料區（svc::kCallData 個 byte）；nullptr = 不能叫它
// 提供的那一邊。fn 一定要 answer 一次，可以晚一點（裝置做完才回）。每個客戶同時最多一個請求，所以 client（第幾個客戶）就認得出是哪個請求
//   zt::serve<rpc::blkd::read>([](int client, const rpc::blkd::transfer_request& q) { … zt::answer<rpc::blkd::read>(client, {}); });
void serve(uint32_t number, uint32_t size, void (*fn)(int client, const void* request, void (*user)()), void (*user)());
template <class R> void serve(void (*fn)(int client, const typename R::Request& request)) {
    serve(R::kNumber, R::Request::kSize, [](int client, const void* from, void (*user)()) {
        typename R::Request q{};
        for (uint32_t i = 0; i < R::Request::kSize; ++i) reinterpret_cast<uint8_t*>(&q)[i] = static_cast<const uint8_t*>(from)[i];
        q.tidy();
        reinterpret_cast<void (*)(int, const typename R::Request&)>(user)(client, q);
    }, reinterpret_cast<void (*)()>(fn));
}
void answer(int client, const void* reply, uint32_t size);
template <class R> void answer(int client, const typename R::Reply& reply) { answer(client, &reply, R::Reply::kSize); }
uint8_t* client_data(int client);                // 和它共用的資料區
void on_client_gone(void (*fn)(int client));     // 它死了或重啟過：放掉它拿著的東西
bool calls(const char* service);                 // 能叫的那支現在在不在

// z-init 送來的事件先給 fn 看，回 true 就不給主圖了
void on_message(bool (*fn)(const char* event, const zeton::svc::Body& body));
// 圖上自訂的對象（<send target="#_target">）：框架不認得的交給 fn。Failed：圖會收到 error.communication
enum class Sent : uint8_t { NotMine, Ok, Failed };
void on_send(Sent (*fn)(int from, const char* target, const char* event, const zeton::svc::Body& body));
// 圖上 <send target="#z-init">：gfx.* 給 z-screen、agent.* 給 z-fix。只有 services.xml 有寫 <need> 的才算數
bool to_init(const char* event, const zeton::svc::Body& body); // 只有負責除錯的那支：叫 z-init 對服務做事
template <class M> bool to_init(const M& m) { return to_init(M::kName, zeton::svc::pack(m)); }
} // namespace zt
