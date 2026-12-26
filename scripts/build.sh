#!/usr/bin/env bash
# Zeton 建置（Linux / macOS / WSL）：build.sh [架構] [release]。出貨版在 build/release-<架構>
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${1:-x86_64}"
OUT="$ROOT/build/$ARCH"; REL=OFF
[ "${2:-}" = release ] && { OUT="$ROOT/build/release-$ARCH"; REL=ON; }
cmake -S "$ROOT" -B "$OUT" -G Ninja \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang \
  -DZETON_ARCH="$ARCH" -DZETON_RELEASE=$REL
cmake --build "$OUT"
if [ $REL = ON ] && grep -rla '\.zeton\.messages' "$OUT/esp" "$OUT/services"; then
  echo "失敗：出貨版不能帶 event 的定義（.zeton.messages），上面這些有"; exit 1
fi
echo "完成：$OUT"
