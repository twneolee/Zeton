// Zeton libs/text — 文字頁：看板的字放在一塊共用記憶體，z-init 寫、z-gfx 只能讀（階段二 §9.1）
//
// 誰在畫都用同一份程式（Screen）：每 100 ms 看一次，只畫有變的字。讀到寫一半的沒關係，下一次就對了。
// 讀的人不相信內容：行數、顏色、字碼都先檢查才拿來用。
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <zeton/states.h>

namespace zeton::text {

constexpr uint32_t kCols = 100, kRows = 52;
constexpr int kGlyphW = 9, kGlyphH = 18;           // 英文一個字；中文兩倍寬
constexpr uint16_t kWide = 0xFFFF;                 // 前一格是中文字，這格是它的右半邊
enum Color : uint8_t { kText, kDim, kGood, kWarn, kBad, kColors };

struct Page {
    static constexpr uint64_t kMagic = 0x545845545F54455Aull; // "ZET_TEXT"
    volatile uint64_t magic;
    volatile uint32_t changes;                     // 字變了就加一：看得出畫的人有沒有跟上
    volatile uint32_t cols, rows;                  // 畫面放得下幾個字（最多 kCols × kRows）
    // 畫面分上下兩半。看板那一頁：下半從第幾列開始，0 = 沒有下半。下半那一頁：1 = 有人在用
    volatile uint32_t lower;
    volatile uint8_t color[kRows];
    volatile uint16_t cell[kRows][kCols];          // Unicode；0 和空白一樣
};
constexpr uint32_t kPictureRows = 4;               // 看流程圖時命令列留幾行
uint32_t picture_height(uint32_t height);          // 圖可以畫多高，點
constexpr uint32_t kPages = 3;
static_assert(sizeof(Page) <= kPages * 4096);

// 把一行 UTF-8 寫進去，後面補空白；放不下的切掉。內容和原來一樣就不算改變
void put(Page& p, uint32_t row, const char* utf8, Color color);

// states.tbl（zeton/states.h）。檔案不對就當作沒有
class States {
    const uint8_t* at = nullptr;
    const states::Header& h() const { return *reinterpret_cast<const states::Header*>(at); }
  public:
    bool open(const void* data, uint64_t size);
    const states::Chart* chart(const char* service) const;
    const states::State* state(const states::Chart* c, uint32_t i) const { return reinterpret_cast<const states::State*>(at + h().states) + c->first + i; }
    const char* note(const states::State* s) const { return s->note ? reinterpret_cast<const char*>(at + s->note) : ""; }
    const uint8_t* glyph(uint16_t code) const;     // 沒有這個字 = nullptr
};

uint32_t decode(const char*& s);                   // UTF-8 的下一個字；壞掉的當成 '?'
uint8_t alpha(uint16_t code, int x, int y, const States& font); // 一個字的第 x、y 點多濃（0–255）。英文 9×18、其他 18×18；沒有這個字是方框

class Screen {
    volatile uint32_t* fb = nullptr;
    uint32_t stride = 0;
    uint16_t shown[kRows][kCols];
    uint8_t color[kRows];
    uint32_t ink[kColors][256]; // 每種顏色、每種濃淡在這個畫面上的點，先算好
    uint32_t seen = 0;
    bool fresh = false;
    void cell(uint32_t row, uint32_t col, uint16_t code, const uint32_t (&ink)[256], const States& font);
  public:
    uint32_t cols = 0, rows = 0;
    static uint32_t fit_cols(uint32_t width);
    static uint32_t fit_rows(uint32_t height);
    void open(volatile uint32_t* pixels, uint32_t width, uint32_t height, uint32_t stride, uint32_t format); // 整個畫面塗成底色，接著的 draw 會全部重畫
    void close() { fb = nullptr; }
    explicit operator bool() const { return fb; }
    void draw(const Page& p, const Page* low, const States& font); // low：下半的那一頁，看 p.lower 要不要畫
};

} // namespace zeton::text
