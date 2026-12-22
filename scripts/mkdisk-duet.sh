#!/usr/bin/env bash
# 做一顆「只有 BIOS 的機器也能開 Zeton」的硬碟映像：GPT ＋ FAT32 ESP ＋ OpenDuet
#   BIOS → boot0（MBR）→ boot1f32（ESP 開機磁區）→ boot（DUET：建出 UEFI 環境）→ BDS
#   → \EFI\OC\OpenCore.efi（= Zeton 的 BOOTX64.EFI）→ kernel
#
#   scripts/mkdisk-duet.sh [OpenCore 發行包 .zip 或解開的目錄]
# 沒給參數：下載 acidanthera/OpenCorePkg 最新的 RELEASE.zip（放在 build/opencore，之後重用）。
# 先建好 x86_64：scripts/build.sh x86_64。需要 node、curl、unzip。
# 輸出：build/x86_64/zeton-duet.img（模擬器 PC 平台掛成硬碟、從硬碟開機；也可以寫進隨身碟給舊電腦）
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ESP="$ROOT/build/x86_64/esp"
OUT="${ZETON_DUET_IMG:-$ROOT/build/x86_64/zeton-duet.img}"
[ -f "$ESP/EFI/BOOT/BOOTX64.EFI" ] || { echo "找不到 $ESP（先執行 scripts/build.sh x86_64）"; exit 1; }

SRC="${1:-${ZETON_OPENCORE:-}}"
CACHE="$ROOT/build/opencore"
if [ -z "$SRC" ]; then
  if [ ! -d "$CACHE/pkg" ]; then
    mkdir -p "$CACHE"
    URL=$(curl -fsSL https://api.github.com/repos/acidanthera/OpenCorePkg/releases/latest \
      | grep -o '"browser_download_url": *"[^"]*RELEASE\.zip"' | head -1 | sed 's/.*"\(https[^"]*\)"$/\1/')
    [ -n "$URL" ] || { echo "找不到 OpenCore 的 RELEASE.zip（可以手動下載後當參數傳入）"; exit 1; }
    echo "下載 $URL"
    curl -fL -o "$CACHE/OpenCore.zip" "$URL"
    unzip -q -o "$CACHE/OpenCore.zip" -d "$CACHE/pkg"
  fi
  SRC="$CACHE/pkg"
elif [ -f "$SRC" ]; then
  rm -rf "$CACHE/zip" && mkdir -p "$CACHE/zip"
  unzip -q -o "$SRC" -d "$CACHE/zip"
  SRC="$CACHE/zip"
fi
LEGACY=$(find "$SRC" -type d -iname LegacyBoot | head -1)
[ -n "$LEGACY" ] || { echo "$SRC 裡沒有 Utilities/LegacyBoot"; exit 1; }

node "$ROOT/../tools/mkdisk/mkdisk.mjs" --esp "$ESP" -o "$OUT" --size 64 --duet "$LEGACY"
