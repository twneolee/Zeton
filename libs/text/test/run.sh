#!/usr/bin/env bash
# 文字頁、畫字、states.tbl 的主機端測試：bash libs/text/test/run.sh
set -euo pipefail
cd "$(dirname "$0")/../../.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CXX=${CXX:-g++}
$CXX -std=c++20 -Wall -Wextra -Iinclude tools/states/main.cpp -o "$T/states"
$CXX -std=c++20 -Wall -Wextra -g -fsanitize=address,undefined -Iinclude libs/text/text.cpp libs/text/test/text_test.cpp -o "$T/test"
cat > "$T/a.scxml" <<'X'
<!-- <state id="not_this"> -->
<scxml name="a" initial="one">
  <state id="one" initial="two"> <!-- 外面：說明 -->
    <transition event="x" cond="a > b" target="three"/> <!-- 這個是轉移的說明 -->
    <state id="two"/> <!-- 裡面 → a -->
    <!-- 這一行不是誰的說明 -->
  </state>
  <parallel id="three">
    <!-- 換行了，不算 --><state id="four"><transition event="y"/></state> <!-- 不算 -->
  </parallel>
  <final id="end"/> <!-- 結束𠮷 -->
</scxml>
X
"$T/states" tools/states/cjk18.bin -o "$T/a.tbl" z-a="$T/a.scxml" z-b="$T/a.scxml" 2>"$T/err"
grep -q '𠮷' "$T/err" # 字型沒有的字要說
"$T/test" "$T/a.tbl"
