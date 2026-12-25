#!/usr/bin/env bash
# 做一個 USB 開機映像，拿到真的 PC（UEFI、關掉 Secure Boot）上測試，並把日誌收回隨身碟
#   scripts/mkusb.sh [x86_64]        先建好：scripts/build.sh x86_64。需要 node
# 輸出 build/<架構>/zeton-usb.img。寫進隨身碟（整支會被蓋掉）：balenaEtcher，或 dd
# 怎麼用：docs/實機測試.md
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${1:-x86_64}"; OUT="${2:-$ROOT/build/${ZETON_RELEASE:+release-}$ARCH/zeton-usb.img}"
[ -d "$ROOT/build/${ZETON_RELEASE:+release-}$ARCH/esp/EFI" ] || { echo "找不到 build/${ZETON_RELEASE:+release-}$ARCH/esp（先執行 scripts/build.sh $ARCH）"; exit 1; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
cp -r "$ROOT/build/${ZETON_RELEASE:+release-}$ARCH/esp" "$T/esp"
mkdir -p "$T/esp/Zeton/logs" # 有這個目錄，loader 和 kernel 才會收日誌
printf 'Zeton writes one log-NN.txt here for every boot.\r\n' > "$T/esp/Zeton/logs/README.txt"
node "$ROOT/tools/mkdisk/mkdisk.mjs" --esp "$T/esp" -o "$OUT" --size 64
echo "完成：$OUT"
