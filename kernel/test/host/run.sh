#!/usr/bin/env bash
# kernel 裡不碰硬體的部分在主機上測（設計 §12）
#   kernel/test/host/run.sh [步數]   預設一百萬步，另外用 ASan／UBSan 跑十萬步
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; OS="$HERE/../../.."
OUT="${ZETON_HOST_TEST_OUT:-/tmp/zeton-kernel-test}"; mkdir -p "$OUT"
STEPS="${1:-1000000}"
CXX=""; SAN=()
for c in clang++ g++; do # 有些環境的 clang 沒有附 ASan 執行庫
  command -v $c >/dev/null || continue
  [ -n "$CXX" ] || CXX=$c
  if echo 'int main(){}' | $c -x c++ -fsanitize=address,undefined - -o "$OUT/probe" 2>/dev/null; then SANCXX=$c; SAN=(-fsanitize=address,undefined -fno-sanitize-recover=all); break; fi
done
[ -n "$CXX" ] || { echo "需要 clang++ 或 g++"; exit 1; }
build() { local cxx=$1 out=$2; shift 2; local k="$OS/kernel/core" # 最後的參數是額外旗標
  local src
  case "$out" in cap*) src=("$k/cap.cpp" "$HERE/cap_test.cpp") ;; ipc*) src=(-DZETON_CHECK_THREAD_STATE -I"$OS/libs/scxml/include" "$k"/{cap,aspace,thread,objects,ipc,irq,syscall,trap}.cpp "$OS"/libs/scxml/src/{chart,xml}.cpp "$HERE/ipc_test.cpp") ;; *) src=("$k"/{cap,aspace,thread,objects,ipc,irq}.cpp "$HERE/object_test.cpp") ;; esac
  $cxx -std=c++20 -g -Wall -Wextra "$@" -I"$OS/include" -I"$OS/kernel/include" -I"$OS/kernel/arch/x86_64/include" "${src[@]}" -o "$OUT/$out"; }
build "$CXX" cap -O2
build "$CXX" object -O2
build "$CXX" ipc -O2
"$OUT/cap" "$STEPS" 1
"$OUT/object" $((STEPS / 4)) 1
"$OUT/ipc" $((STEPS / 2)) 1 "$OS/kernel/thread.scxml" "$OS/kernel/trap.scxml"
if [ ${#SAN[@]} -gt 0 ]; then
  build "$SANCXX" cap-san -O1 "${SAN[@]}"
  build "$SANCXX" object-san -O1 "${SAN[@]}"
  build "$SANCXX" ipc-san -O1 "${SAN[@]}"
  for seed in 2 3; do "$OUT/cap-san" $((STEPS / 20)) $seed; "$OUT/object-san" $((STEPS / 40)) $seed; "$OUT/ipc-san" $((STEPS / 10)) $seed "$OS/kernel/thread.scxml" "$OS/kernel/trap.scxml"; done
else echo "注意：沒有 ASan 執行庫，略過"; fi
