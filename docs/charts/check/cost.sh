#!/bin/sh
# 每收一個 event 要幾條指令（x86_64，clang -O2，和核心一樣的最佳化）。要有 clang++、valgrind
set -e
here=$(cd "$(dirname "$0")" && pwd); root=$here/../../..; out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
clang++ -std=c++20 -O2 -fno-exceptions -fno-rtti -I"$root/libs/scxml/include" -I"$root/include" -c "$root/libs/scxml/src/chart.cpp" -o "$out/c.o"
clang++ -std=c++20 -O2 -fno-exceptions -fno-rtti -I"$root/libs/scxml/include" -I"$root/include" -c "$root/libs/scxml/src/xml.cpp" -o "$out/x.o"
clang++ -std=c++20 -O2 -I"$root/libs/scxml/include" -I"$root/include" "$here/cost.cpp" "$out/c.o" "$out/x.o" -o "$out/cost"
count() { valgrind --tool=none "$out/cost" "$here/.." "$1" 1 >/dev/null 2>&1; valgrind --tool=callgrind --callgrind-out-file=/dev/null "$out/cost" "$here/.." "$1" "$2" 2>&1 | sed -n 's/.*Collected : //p'; }
"$out/cost" "$here/.." | while IFS="$(printf '\t')" read -r i n name; do
  a=$(count "$i" 1000); b=$(count "$i" 3000); set -- $("$out/cost" "$here/.." "$i" 300000)
  echo "$name：每個 event $(( (b - a) / 2000 / n )) 條指令，$1 ns；整段 $(( (b - a) / 2000 )) 條；圖占 $2 bytes"
done
