#!/usr/bin/env bash
# kernel 裡不碰硬體的部分在主機上測（設計 §12）
#   os/kernel/test/host/run.sh [步數]   預設一百萬步，另外用 ASan／UBSan 跑十萬步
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
build() { local cxx=$1 out=$2; shift 2
  $cxx -std=c++20 -g -Wall -Wextra "$@" -I"$OS/include" -I"$OS/kernel/include" -I"$OS/kernel/arch/x86_64/include" \
    "$OS/kernel/core/cap.cpp" "$HERE/cap_test.cpp" -o "$OUT/$out"; }
build "$CXX" cap -O2
"$OUT/cap" "$STEPS" 1
if [ ${#SAN[@]} -gt 0 ]; then
  build "$SANCXX" cap-san -O1 "${SAN[@]}"
  for seed in 2 3; do "$OUT/cap-san" $((STEPS / 20)) $seed; done
else echo "注意：沒有 ASan 執行庫，略過"; fi
