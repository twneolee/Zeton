# libs/scxml — freestanding SCXML 直譯器（loader、kernel、使用者空間的服務）

kernel 裡執行每個模組的 W3C SCXML 狀態圖。不用例外、RTTI、標準函式庫，記憶體全部來自呼叫者給的 `Arena`。

```
include/zeton/scxml/arena.h   線性配置器
include/zeton/scxml/xml.h     極簡 XML 解析
include/zeton/scxml/chart.h   直譯器（Chart）
include/zeton/scxml/api.h     使用者空間共用的那一份：固定位址、開頭是函式表
src/xml.cpp  src/chart.cpp
shared/                       共用映像 libscxml.img 的表和 linker script（不能有可寫的資料，有就建置失敗）
test/run_chart.cpp            主機端：跑一張圖印 trace，J.A.R.V.I.S 的 emulator/tests/scxml-cpp.test.mjs 拿來和 JS 版比對
```

## 支援範圍

- `<state>` `<parallel>` `<final>` `<initial>`、`initial` 屬性
- `<transition event cond target type>`、eventless 轉移、事件前綴與 `*` 比對
- `<onentry>` `<onexit>`，可執行內容 `<raise>` `<send event target>` `<log>` `<if>/<elseif>/<else>`
- 內部 / 外部佇列、`done.state.<id>`、`error.execution`
- `cond` 只支援 `In('id')`、`!In('id')`、`true`、`false`（kernel 沒有 ECMAScript）
- 上限：每張圖 64 個 state（configuration 是 64 位元 bitset）、128 條轉移、佇列 32
- `<invoke id type src>`：宿主給了 `on_invoke` 才支援（kernel 沒給，載入時拒絕）。`<param>`、`srcexpr`、`autoforward` 等一律拒絕載入，不會悄悄忽略；每張圖最多 16 個
- 不支援（回報 `error.execution`）：`<assign>` `<script>` `<foreach>`、datamodel 運算式；`<history>` 載入時拒絕

## 與 JS 直譯器一致

演算法與 `emulator/web/js/scxml/interpreter.js` 相同（W3C 附錄 D），state 編號規則也相同
（`<scxml>` = 0，其餘依文件前序）。開發時用兩者跑同一組狀態圖與事件，trace 逐行比對完全一致，
所以 kernel 經 trace 裝置送出的編號，模擬器可以直接對回名稱。

## kernel 怎麼用

- `kernel/core/module_manager.cpp`：每個 `*.scxml` 開機模組建立一個 `Chart`，`hooks` 接到
  trace 裝置、state 動作（`ZETON_STATE_ACTION`）、跨模組 `<send target="#模組名">`、`<log>`
- `kernel/core/kmain.cpp`：`kernel.scxml` 驅動開機順序，kmain 只送 `done`

## 停在 executable content（模擬器的動作中斷點）

`Chart::load` 依文件順序幫每個可執行元素編號（`XmlElement::exec_id`，規則與 JS 直譯器的 `tagExec` 相同：
`<onentry>` `<onexit>` `<transition>` 區塊裡的子元素一個一號，`<elseif>` `<else>` `<param>` `<content>` 除外，`<if>`／`<foreach>` 的子元素接著往下編）。
`exec()` 執行每個元素之前送 `Trace::Exec`（編號），trace 裝置的 Exec 紀錄 = `u16 編號`。
模擬器用同一份 .scxml 對回元素，命中中斷點時停下 CPU——停在送出紀錄的那條指令，動作還沒執行。

