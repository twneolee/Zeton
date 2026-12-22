// Zeton libs/scxml — 極簡 XML 解析（freestanding）
// 支援：元素、屬性、文字、註解、CDATA、<?...?>、<!DOCTYPE>、實體（具名 5 個 + 數字，數字只取 ASCII）
#pragma once
#include <zeton/scxml/arena.h>

namespace zeton::scxml {

struct XmlAttr {
    const char* name;
    const char* value;
    XmlAttr* next;
};

struct XmlElement {
    const char* tag;        // 含命名空間前綴（若有）
    XmlAttr* attrs;
    XmlElement* first_child;
    XmlElement* next_sibling;
    const char* text;       // 第一段非空白文字（<log>、<script> 用），沒有則 nullptr
    uint16_t exec_id;       // 可執行元素的編號 + 1（Chart::load 設定；0 = 不是可執行元素）
};

// 失敗回傳 nullptr，*error 為英文錯誤訊息（序列埠字型只有 ASCII）
XmlElement* parse_xml(const char* src, size_t len, Arena& arena, const char** error);

const char* xml_attr(const XmlElement* e, const char* name);
const char* xml_local(const char* tag); // 去掉 "prefix:"

// freestanding 字串工具
bool str_eq(const char* a, const char* b);
size_t str_len(const char* s);

} // namespace zeton::scxml
