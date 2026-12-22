#!/usr/bin/env bash
# 把 docs/claude/Zeton-*.md（正本）同步到 os/docs/
#   os/scripts/sync-docs.sh           複製
#   os/scripts/sync-docs.sh --check   只檢查；不一致時列出檔名、結束碼 1
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SRC="$ROOT/docs/claude"; DST="$ROOT/os/docs"; bad=0
for f in "$SRC"/Zeton-*.md; do
  n="$(basename "$f")"
  cmp -s "$f" "$DST/$n" && continue
  if [ "${1:-}" = --check ]; then echo "不一致：os/docs/$n"; bad=1; else cp "$f" "$DST/$n"; echo "已同步：os/docs/$n"; fi
done
# 正本已經改名或刪除、os/docs 還留著的（只提醒，不自動刪）
for f in "$DST"/Zeton-*.md; do
  [ -e "$f" ] || continue
  [ -e "$SRC/$(basename "$f")" ] || { echo "正本已經沒有：os/docs/$(basename "$f")"; bad=1; }
done
exit $bad
