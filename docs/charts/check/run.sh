#!/bin/sh
# 檢查 docs/charts 的圖：靜態檢查、終點、放在一起跑（基本服務 3000 輪、除錯流程 20000 輪、畫面和 AI 6000 輪、命令列 20000 輪）。改了圖就跑一次
set -e
here=$(cd "$(dirname "$0")" && pwd); root=$here/../../..; out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
python3 "$here/lint.py" "$here/.."
for t in ends together debug screen_ai shell; do
  ${CXX:-g++} -std=c++20 -O2 -I"$root/libs/scxml/include" -I"$root/include" "$here/$t.cpp" "$root"/libs/scxml/src/*.cpp -o "$out/$t"
  "$out/$t" "$here/.."
done
