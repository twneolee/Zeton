#!/bin/sh
# 檢查 docs/charts 的圖：靜態檢查、終點、放在一起跑（磁碟、USB、鍵盤、網路、TLS、張量池 3000 輪、除錯流程 20000 輪、畫面和 AI 6000 輪、命令列 20000 輪、登入 10000 輪、交接換版、用網路除錯、新舊並存各 20000 輪、記憶體 20000 輪、從瀏覽器連回來、通知管理者、桌面、關機、輸入法、問助手、提醒和背景工作各 10000 輪）。改了圖就跑一次
set -e
here=$(cd "$(dirname "$0")" && pwd); root=$here/../../..; out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
python3 "$here/lint.py" "$here/.."
for t in ends services debug screen_ai shell login later memory web notice desktop power ime assist plan; do
  ${CXX:-g++} -std=c++20 -O2 -I"$root/libs/scxml/include" -I"$root/include" "$here/$t.cpp" "$root"/libs/scxml/src/*.cpp -o "$out/$t"
  "$out/$t" "$here/.."
done
