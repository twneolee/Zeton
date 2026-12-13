#!/usr/bin/env bash
# NovaOS 建置（Linux / macOS / WSL）
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${1:-x86_64}"
cmake -S "$ROOT" -B "$ROOT/build/$ARCH" -G Ninja \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang \
  -DWUJI_ARCH="$ARCH"
cmake --build "$ROOT/build/$ARCH"
echo "完成：$ROOT/build/$ARCH"
