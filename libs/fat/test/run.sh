#!/usr/bin/env bash
# libs/fat 的主機端測試：和 mkdisk 的讀法、（有的話）mtools 比內容，再隨機改壞 2 萬次
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
CXX=clang++; echo 'int main(){}' | clang++ -x c++ -fsanitize=address - -o "$T/probe" 2>/dev/null || CXX=g++
$CXX -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all "$ROOT/libs/fat/fat.cpp" "$ROOT/libs/fat/test/fat_test.cpp" -o "$T/fat"
mkdir -p "$T/esp/EFI/BOOT" "$T/esp/很長的資料夾名稱/裡面" "$T/esp/Zeton/logs"
printf hello > "$T/esp/EFI/BOOT/BOOTX64.EFI"; head -c 300000 /dev/urandom > "$T/esp/Zeton/Some Long File Name.bin"; printf '中文內容' > "$T/esp/很長的資料夾名稱/裡面/說明書第一版.txt"; : > "$T/esp/Zeton/empty.txt"
for i in $(seq 1 60); do echo "$i" > "$T/esp/Zeton/logs/file-number-$i.log"; done
node "$ROOT/tools/mkdisk/mkdisk.mjs" --esp "$T/esp" -o "$T/a.img" --size 64 > /dev/null
"$T/fat" "$T/a.img" | sort > "$T/ours"
(cd "$T/esp" && find . -type f -printf '%P\n' | while read -r f; do python3 -c 'import sys,zlib;b=open(sys.argv[1],"rb").read();print("%08x %d /%s"%(zlib.crc32(b),len(b),sys.argv[1]))' "$f"; done) | sort > "$T/want"
diff "$T/want" "$T/ours" && echo "內容一樣：$(wc -l < "$T/want") 個檔案"
"$T/fat" "$T/a.img" "${1:-20000}"
