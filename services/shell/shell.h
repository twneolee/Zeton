// z-shell 的兩個檔案共用的（設計：階段二 §7）
//   shell.cpp     class shell     主圖 z-shell.scxml：還有沒有終端機可以用
//   session.cpp   class session   z-session.scxml：一個終端機，每個一份
//   pane.cpp      class pane      鍵盤那個終端機的畫面：螢幕下半
//   files.cpp     class lister    ls、cat、find：問 z-fsd，一次做一點，session 每次醒來叫一次；不送 event
#pragma once
#include "../../libs/text/text.h"
#include <zeton/service.h>
#include <zeton/service_abi.h>
#include <zeton/sys.h>
#include <zeton/words.h>

using namespace zeton;

class lister {
  public:
    enum class What : uint8_t { None, Ls, Cat, Find, Send }; // Send：把檔案交給 z-init（reload、update）
    enum class Step : uint8_t { More, Done, Failed }; // More：還有，等一下再叫
    void begin(What what, const char* about);
    Step go(char* text, uint32_t cap, uint32_t& size); // 接著寫進 text
    bool send(const char* service, const char* kind, const char* from, char* text, uint32_t cap, uint32_t& size); // 整份交過去。false = text 是原因
    void stop();                      // 中途不做了：開著的檔案關掉

  private:
    What what = What::None;
    char path[256] = {}, about[120] = {}; // find：現在在哪個資料夾、找什麼
    uint32_t file = 0, count = 0, seen = 0;
    uint64_t at = 0, total = 0;
    struct Level { uint32_t index; uint16_t length; } level[16] = {}; // find：每一層看到第幾個、那一層的路徑多長
    int depth = 0;
};

class pane {
    static constexpr uint32_t kLines = text::kRows;
    svc::Term* term = nullptr;        // nullptr：這個終端機不用我們畫，或沒有畫面
    char lines[kLines][text::kCols * 3 + 4] = {}; // 一行最多 kCols 格
    uint32_t at = 0, n = 0, width = 0; // 正在寫第幾行、寫到第幾個 byte、第幾格
    uint32_t seen = 0;                // 正在打的那一行，上次看到第幾版
    bool dirty = true;
    words::Utf8 coming;
    void newline();
    void put(const char* s, uint32_t bytes, uint32_t w);
  public:
    bool open(svc::Term* t);
    void draw(bool usable);           // 每次醒來
};

class session {
    const char* peer = nullptr;       // 送字進來的那支（#_peer）
    svc::Term* term = nullptr;        // 和它共用的那一頁
    int me = -1;                      // 我是第幾份圖

    static constexpr uint32_t kColumns = 71; // 一行最多打幾格：80 格的終端機，加上提示字不會折行（折了就清不乾淨）
    char typed[120] = {};             // 正在打的（UTF-8）
    uint32_t n = 0;
    words::Utf8 coming;               // 收到一半的字
    uint8_t escape = 0;               // 方向鍵這種送一串：1 = 收到 ESC、2 = 後面還有。整串不要
    char ahead[256] = {};             // 命令還沒做完就先打的，等一下再看
    uint32_t waiting = 0;

    struct Command;
    static const Command kCommands[];
    char line[120] = {};              // 正在做的那一行
    const Command* command = nullptr;
    char args[120] = {};
    uint64_t number = 0;              // 同意的檢查碼、工作編號、日誌位置
    uint64_t next = 0;                // 下次什麼時候問
    bool stopping = false;
    lister files;
    msg::session::view looking{};     // 螢幕上在看哪一張流程圖
    uint8_t copies = 1;               // 那支服務有幾份圖
    uint16_t first = 1;               // 現在畫的從第幾行開始
    void keys();
    void aim(uint64_t how);
    void refused();

    bool fetch(char* const* word, uint32_t count); // 先把檔案整份讀進記憶體

    char text[4096] = {};             // 要印的結果
    uint32_t size = 0, sent = 0;

    void show(const char* prompt);    // 最下面那一行：提示字＋正在打的
    void say(const char* s);          // 結果換成這一句
    void more(const char* s);         // 接在後面
    void help(const char* about);
    void keep(const zt::Managed& r);  // 結果是 z-init 給的
    void fail(const zt::Managed& r);  // 照結果送 error.*
    bool pump();                      // 印得出去多少算多少。true = 印完了
    bool edit(char c);                // 打字、退格。true = 按了 Enter
    void ask();                       // 問工作做到哪裡

  public:
    bool usable = false;              // 現在可以用
    bool open(const zt::Terminal& t);
    bool tick();                      // 每次醒來；回傳 true = 還有事，50 ms 後再看一次

    ZT_ENTER(session, offline);
    ZT_ENTER(session, online) { usable = true; }
    ZT_EXIT(session, online) { usable = false; }
    ZT_ENTER(session, prompt);
    ZT_ON(session, prompt, timeout) { zt::timeout(30000); }
    ZT_ENTER(session, parsing);
    ZT_ENTER(session, confirming);
    ZT_ON(session, confirming, answer_no) { say("什麼都沒做"); }
    ZT_ON(session, confirming, key_cancel) { say("什麼都沒做"); }
    ZT_ON(session, confirming, timeout) { say("30 秒沒有回答，什麼都沒做"); }
    ZT_ENTER(session, running);
    ZT_ON(session, running, timeout) { say("5 秒沒有回答，做不起來。打 ps 看是哪一支服務沒有在跑"); }
    ZT_ENTER(session, working);
    ZT_ENTER(session, cancelling);
    ZT_ON(session, cancelling, timeout) { say("停不下來，它還在做；這裡不等了，打 ps 看得到"); }
    ZT_ENTER(session, charting);
    ZT_EXIT(session, charting) { escape = 0; show(""); }
    ZT_ON(session, charting, timeout) { zt::timeout(1000); }
    ZT_ON(session, charting, chart_failed) { refused(); }
    ZT_ON(session, charting, error_invoke_chart) { say("另一個終端機正在看流程圖，或 z-chart 叫不起來。打 ps 看看"); }
    void fill(msg::session::view& m) { m = looking; }
    ZT_ENTER(session, printing);
    ZT_ENTER(session, absent);
    ZT_ON(session, absent, timeout) { zt::timeout(30000); }
};
