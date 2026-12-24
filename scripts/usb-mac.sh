#!/bin/bash
# Mac：把 USB 映像寫進隨身碟，或把隨身碟裡的日誌拿回來
#   scripts/usb-mac.sh write [映像]   預設 build/x86_64/zeton-usb-s9.img，沒有就 zeton-usb.img
#   scripts/usb-mac.sh logs           日誌複製到 build/usb-logs/
# 只列得出外接的實體磁碟；寫入前要自己打出磁碟名稱。要 macOS 的管理者密碼（sudo）
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
die() { echo "$*" >&2; exit 1; }
[ "$(uname)" = Darwin ] || die "這支只給 macOS 用"
info() { diskutil info "$1" | sed -n "s/^ *$2: *//p" | head -1; }

pick() { # 結果放在 DISK
  local list d ans
  list="$(diskutil list external physical | awk '/^\/dev\/disk/ { sub("/dev/", "", $1); print $1 }')"
  [ -n "$list" ] || die "找不到外接的磁碟。隨身碟插好了嗎？"
  echo "外接的磁碟："
  for d in $list; do echo "  $d   $(info "$d" 'Device \/ Media Name')   $(info "$d" 'Disk Size' | sed 's/ (.*//')"; done
  printf '要用哪一個？打出名稱（例如 %s），直接按 Enter 取消：' "$(echo "$list" | head -1)"
  read -r ans
  DISK=""
  for d in $list; do [ "$ans" = "$d" ] && DISK="$d"; done
  [ -n "$DISK" ] || die "取消，什麼都沒做。"
}

case "${1:-}" in
write)
  IMG="${2:-$ROOT/build/x86_64/zeton-usb-s9.img}"
  [ -n "${2:-}" ] || [ -f "$IMG" ] || IMG="$ROOT/build/x86_64/zeton-usb.img"
  [ -f "$IMG" ] || die "找不到映像：$IMG"
  SIZE=$(stat -f %z "$IMG"); [ "$SIZE" -gt 0 ] && [ $((SIZE % 1048576)) -eq 0 ] || die "映像大小不對：$SIZE"
  echo "映像：$IMG"
  pick
  echo; diskutil list "$DISK"; echo
  echo "$DISK 上面的資料會全部消失，不能復原。"
  printf '確定的話，再打一次 %s：' "$DISK"; read -r again
  [ "$again" = "$DISK" ] || die "取消，什麼都沒做。"
  diskutil unmountDisk "$DISK" || die "卸載失敗：有程式正在用這支隨身碟"
  echo "寫入中（可能要輸入 Mac 的密碼，打字時不會顯示）…"
  sudo dd if="$IMG" of="/dev/r$DISK" bs=1m || die "寫入失敗"
  sync
  diskutil unmountDisk "$DISK" >/dev/null 2>&1
  echo "讀回來核對…"
  want=$(shasum -a 256 < "$IMG" | cut -d' ' -f1)
  got=$(sudo dd if="/dev/r$DISK" bs=1m count=$((SIZE / 1048576)) 2>/dev/null | shasum -a 256 | cut -d' ' -f1)
  [ "$want" = "$got" ] || die "核對不符：隨身碟可能壞了，換一支再試"
  diskutil eject "$DISK" >/dev/null 2>&1
  echo "完成，內容核對過了，可以拔掉。" ;;
logs)
  pick
  sudo diskutil mount readOnly "${DISK}s1" || die "掛載失敗：這支不是 Zeton 的隨身碟？"
  AT="$(info "${DISK}s1" 'Mount Point')"
  OUT="$ROOT/build/usb-logs"; mkdir -p "$OUT"
  { date; echo "掛載在：${AT}"; ls -la "$AT/Zeton/logs"; } > "$OUT/last-run.txt" 2>&1 # 出問題時看這個
  if ! ls "$AT/Zeton/logs" >/dev/null 2>&1; then
    cat "$OUT/last-run.txt"
    echo "讀不到隨身碟的 Zeton/logs。上面若是 Operation not permitted：到「系統設定 → 隱私權與安全性 → 檔案與檔案夾」，允許終端機讀取卸除式卷宗，再跑一次"
  elif ls "$AT"/Zeton/logs/log-*.txt >/dev/null 2>&1; then
    cp "$AT"/Zeton/logs/log-*.txt "$OUT"/ && echo "日誌在 ${OUT} ：" && ls "$OUT" || echo "複製失敗"
  else echo "隨身碟讀得到，但裡面沒有日誌（重開機後要再從 USB 開一次，才會存）"; fi
  diskutil eject "$DISK" >/dev/null 2>&1; echo "可以拔掉了。" ;;
*) sed -n '2,5p' "$0"; exit 1 ;;
esac
