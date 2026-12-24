#!/usr/bin/env bash
# Zeton UEFI Loader 主機端測試：假的 UEFI 韌體跑 loader 的真實程式（三個架構的設定），檢查交接結果，存下開機畫面 PNG
#
#   先建置三個架構（要用到各自的 ESP：kernel.elf、模組）：scripts/build.sh x86_64 / aarch64 / riscv64
#   bash boot/uefi/test/host/run.sh [輸出目錄，預設 /tmp/zeton-loader-test]
# 需要主機的 clang++（Linux 或 macOS；kernel 放在固定位址，用 mmap MAP_FIXED_NOREPLACE → Linux）
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OS="$(cd "$HERE/../../../.." && pwd)"
OUT="${1:-/tmp/zeton-loader-test}"
mkdir -p "$OUT"
cmake -DIN="$OS/boot/scxml/loader.scxml" -DOUT="$OUT/loader_scxml.inc" -P "$HERE/embed.cmake"

ARCHS=(x86_64 aarch64 riscv64)
pass=0
run() { # 名稱 架構編號 參數…
  local name=$1 id=$2; shift 2
  if "$OUT/mock-${ARCHS[$id]}" --scenario "$name" "$@" > "$OUT/$name.log" 2>&1; then
    pass=$((pass + 1)); sed 's/^/    /' "$OUT/$name.log"
  else
    echo "失敗：$name"; cat "$OUT/$name.log"; exit 1
  fi
}

# ACPI／DTB 解析（platform.cpp）：正常的表格、互補、故意弄壞（ASan 抓越界）
SAN=(-fsanitize=address,undefined -fno-sanitize-recover=all) PCXX=""
for c in clang++ g++; do
  if echo 'int main(){}' | "$c" -x c++ "${SAN[@]}" -o "$OUT/san-probe" - 2>/dev/null; then PCXX=$c; break; fi
done
[ -n "$PCXX" ] || { echo "注意：clang++、g++ 都沒有 ASan 執行庫，platform 測試不檢查越界"; PCXX=clang++; SAN=(); }
"$PCXX" -std=c++20 -O1 -g -Wall -Wextra ${SAN[@]+"${SAN[@]}"} -I "$OS/include" -I "$OS/boot/uefi" \
  "$HERE/platform_test.cpp" "$OS/boot/uefi/platform.cpp" -o "$OUT/platform-test"
"$OUT/platform-test"

for id in 0 1 2; do
  a=${ARCHS[$id]}
  esp="$OS/build/$a/esp"
  [ -f "$esp/Zeton/kernel.elf" ] || { echo "找不到 $esp（先 scripts/build.sh $a）"; exit 1; }
  clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-parameter -DZT_UEFI -DZETON_LOADER_TEST=$id \
    -I "$OS/include" -I "$OS/libs/scxml/include" -I "$OS/boot/uefi" -I "$OUT" \
    "$HERE/mock_uefi.cpp" "$OS/boot/uefi/loader.cpp" "$OS/boot/uefi/platform.cpp" "$OS/boot/uefi/console.cpp" "$OS/boot/uefi/splash.cpp" \
    "$OS/libs/scxml/src/xml.cpp" "$OS/libs/scxml/src/chart.cpp" -o "$OUT/mock-$a"
  echo "== $a"

  run "$a-boot-1280x800" $id --esp "$esp" --gop 1280x800 --png "$OUT/$a-boot-1280x800.png" --expect-log "kernel.elf:"
  run "$a-boot-640x480-rgb" $id --esp "$esp" --gop 640x480 --rgb --png "$OUT/$a-boot-640x480.png"
  run "$a-boot-1920x1080" $id --esp "$esp" --gop 1920x1080 --png "$OUT/$a-boot-1920x1080.png"
  run "$a-text-mode" $id --esp "$esp" --gop none --expect-log "GOP: not available" --expect-log "module: kernel.scxml"
  run "$a-ebs-retry" $id --esp "$esp" --ebs-fail 2 --expect-log "ExitBootServices"
  grep -q "ExitBootServices 呼叫 3 次" "$OUT/$a-ebs-retry.log" || { echo "map key 重試次數不對"; exit 1; }
  run "$a-ebs-giveup" $id --esp "$esp" --ebs-fail 9 --expect-fail "ExitBootServices keeps failing"

  # kernel 的載入位址被占用：搬到別的 2 MiB 對齊位址，多要的頁還乾淨
  run "$a-occupied" $id --esp "$esp" --occupy --expect-log "is in use, relocating to"

  # 沒有 kernel.elf
  t="$OUT/esp-$a-nokernel"; rm -rf "$t"; cp -r "$esp" "$t"; rm "$t/Zeton/kernel.elf"
  run "$a-no-kernel" $id --esp "$t" --png "$OUT/$a-no-kernel.png" --expect-fail "missing \\Zeton\\kernel.elf"
  # 別的架構的 kernel
  other=${ARCHS[$(( (id + 1) % 3 ))]}
  t="$OUT/esp-$a-wrongarch"; rm -rf "$t"; cp -r "$esp" "$t"; cp "$OS/build/$other/esp/Zeton/kernel.elf" "$t/Zeton/kernel.elf"
  run "$a-wrong-arch" $id --esp "$t" --expect-fail "kernel.elf is for another CPU"
done

# （狀態圖編輯器存檔會在 <state> 加排版屬性，sed 要容許）
# ESP 上的 loader.scxml：多一個 state（沒有內建動作，直接 done）並用 <log>；壞掉的檔案退回內嵌版本；改流程讓沒有 GOP 變成失敗
esp="$OS/build/x86_64/esp"
t="$OUT/esp-override"; rm -rf "$t"; cp -r "$esp" "$t"
sed -e 's|<transition event="done" target="load_kernel"/>|<transition event="done" target="hello"/>|' \
    -e 's|<state id="load_kernel"\([^>]*\)>|<state id="hello"><onentry><log label="hello" expr="from ESP"/></onentry><transition event="done" target="load_kernel"/></state>\n  <state id="load_kernel"\1>|' \
    "$OS/boot/scxml/loader.scxml" > "$t/Zeton/loader.scxml"
run "override-extra-state" 0 --esp "$t" --png "$OUT/override-extra-state.png" \
  --expect-log "flow: \\Zeton\\loader.scxml from ESP" --expect-log "[loader.scxml] hello: from ESP" --expect-log "hello: no built-in action"
t="$OUT/esp-broken"; rm -rf "$t"; cp -r "$esp" "$t"; echo "<scxml><state" > "$t/Zeton/loader.scxml"
run "override-broken" 0 --esp "$t" --expect-log "rejected" --expect-log "kernel.elf:"
t="$OUT/esp-strict"; rm -rf "$t"; cp -r "$esp" "$t"
sed -e 's|<transition event="error.gop" target="acpi"/>|<transition event="error.gop" target="failed"/>|' "$OS/boot/scxml/loader.scxml" > "$t/Zeton/loader.scxml"
run "override-gop-required" 0 --esp "$t" --gop none --expect-fail "'error.gop' in state 'graphics'"
t="$OUT/esp-stuck"; rm -rf "$t"; cp -r "$esp" "$t"
sed -e 's|<transition event="error.\*" target="failed"/>||' "$OS/boot/scxml/loader.scxml" > "$t/Zeton/loader.scxml"
rm "$t/Zeton/kernel.elf"
run "override-no-error-transition" 0 --esp "$t" --expect-fail "no transition for the last event"

# ---------------- 開機管理程式（bootmgr.cpp）----------------
cmake -DIN="$OS/boot/scxml/bootmgr.scxml" -DOUT="$OUT/bootmgr_scxml.inc" -DVAR=kEmbeddedBootmgrScxml -P "$HERE/embed.cmake"
for id in 0 1 2; do
  a=${ARCHS[$id]}
  clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -DZT_UEFI -DZETON_LOADER_TEST=$id -DZETON_TEST_BOOTMGR \
    -I "$OS/include" -I "$OS/libs/scxml/include" -I "$OS/boot/uefi" -I "$OUT" \
    "$HERE/mock_uefi.cpp" "$OS/boot/uefi/bootmgr.cpp" "$OS/boot/uefi/console.cpp" "$OS/boot/uefi/splash.cpp" \
    "$OS/libs/scxml/src/xml.cpp" "$OS/libs/scxml/src/chart.cpp" -o "$OUT/bootmgr-$a"
done
bm() { # 名稱 架構編號 參數…
  local name=$1 id=$2; shift 2
  if "$OUT/bootmgr-${ARCHS[$id]}" --scenario "$name" "$@" > "$OUT/$name.log" 2>&1; then
    pass=$((pass + 1)); sed 's/^/    /' "$OUT/$name.log"
  else
    echo "失敗：$name"; cat "$OUT/$name.log"; exit 1
  fi
}
echo "== bootmgr"
bm "bootmgr-aarch64" 1 --esp "$OS/build/aarch64/esp" --expect-start 'disk0:\EFI\BOOT\BOOTAA64.EFI'
bm "bootmgr-riscv64" 2 --esp "$OS/build/riscv64/esp" --expect-start 'disk0:\EFI\BOOT\BOOTRISCV64.EFI'

# 一顆碟上有 Zeton、Windows、兩個 Linux（debian 只有 grub、ubuntu 有 shim）；自己在 \EFI\OC\OpenCore.efi
m="$OUT/esp-multi"; rm -rf "$m"; cp -r "$OS/build/x86_64/esp" "$m"
mkdir -p "$m/EFI/Microsoft/Boot" "$m/EFI/ubuntu" "$m/EFI/debian" "$m/EFI/OC"
for f in Microsoft/Boot/bootmgfw.efi ubuntu/shimx64.efi ubuntu/grubx64.efi debian/grubx64.efi OC/OpenCore.efi; do echo x > "$m/EFI/$f"; done
SELF=(--self '\EFI\OC\OpenCore.efi')
bm "bootmgr-default" 0 --esp "$m" "${SELF[@]}" --png "$OUT/bootmgr-menu.png" --expect-start 'disk0:\EFI\BOOT\BOOTX64.EFI' \
  --expect-log "4 boot option(s)" --expect-log "Linux debian" --expect-log '\EFI\ubuntu\shimx64.efi' --reject-log 'OpenCore.efi'
grep -q "選單等了 3.00 秒" "$OUT/bootmgr-default.log" || { echo "倒數不是 3 秒"; exit 1; }
bm "bootmgr-keys-down" 0 --esp "$m" "${SELF[@]}" --keys down,enter --expect-start 'disk0:\EFI\Microsoft\Boot\bootmgfw.efi'
bm "bootmgr-keys-digit" 0 --esp "$m" "${SELF[@]}" --keys 4 --expect-start 'disk0:\EFI\ubuntu\shimx64.efi'
bm "bootmgr-keys-updown" 0 --esp "$m" "${SELF[@]}" --keys down,down,down,down,down,up,enter --expect-start 'disk0:\EFI\debian\grubx64.efi'
bm "bootmgr-fallback" 0 --esp "$m" "${SELF[@]}" --fail-start 'disk0:\EFI\BOOT\BOOTX64.EFI' \
  --expect-start 'disk0:\EFI\Microsoft\Boot\bootmgfw.efi' --expect-log "BOOTX64.EFI returned" --expect-log "boot: Windows"
bm "bootmgr-text-mode" 0 --esp "$m" "${SELF[@]}" --gop none --expect-start 'disk0:\EFI\BOOT\BOOTX64.EFI' --expect-log "> 1. Zeton"
# 全部失敗、什麼都沒有
F=(); for p in '\EFI\BOOT\BOOTX64.EFI' '\EFI\Microsoft\Boot\bootmgfw.efi' '\EFI\debian\grubx64.efi' '\EFI\ubuntu\shimx64.efi'; do F+=(--fail-start "disk0:$p"); done
run_fail() { local name=$1; shift; bm "$name" 0 "$@"; }
if "$OUT/bootmgr-x86_64" --scenario all-fail --esp "$m" "${SELF[@]}" "${F[@]}" --png "$OUT/bootmgr-all-fail.png" --expect-fail "every boot option failed" > "$OUT/bootmgr-all-fail.log" 2>&1; then
  pass=$((pass + 1)); sed 's/^/    /' "$OUT/bootmgr-all-fail.log"; else echo "失敗：bootmgr-all-fail"; cat "$OUT/bootmgr-all-fail.log"; exit 1; fi
e="$OUT/esp-empty"; rm -rf "$e"; mkdir -p "$e/EFI/BOOT"
if "$OUT/bootmgr-x86_64" --scenario nothing --esp "$e" --expect-fail "no bootable operating system found" > "$OUT/bootmgr-nothing.log" 2>&1; then
  pass=$((pass + 1)); sed 's/^/    /' "$OUT/bootmgr-nothing.log"; else echo "失敗：bootmgr-nothing"; cat "$OUT/bootmgr-nothing.log"; exit 1; fi
# 第二顆磁碟：Windows 在 disk 1；開機的那顆（Zeton）要排第一
w="$OUT/esp-win"; rm -rf "$w"; mkdir -p "$w/EFI/Microsoft/Boot"; echo x > "$w/EFI/Microsoft/Boot/bootmgfw.efi"
bm "bootmgr-second-disk" 0 --esp "$OS/build/x86_64/esp" --esp2 "$w" --keys 2 --expect-start 'disk1:\EFI\Microsoft\Boot\bootmgfw.efi' --expect-log "1. Zeton" --expect-log "Windows (disk 1)"
# 自己就是 \EFI\BOOT\BOOTX64.EFI（沒有 Zeton kernel）：不能把自己列進去
g="$OUT/esp-generic"; rm -rf "$g"; mkdir -p "$g/EFI/BOOT" "$g/EFI/Microsoft/Boot"; echo x > "$g/EFI/BOOT/BOOTX64.EFI"; echo x > "$g/EFI/Microsoft/Boot/bootmgfw.efi"
bm "bootmgr-not-self" 0 --esp "$g" --self '\EFI\BOOT\BOOTX64.EFI' --expect-start 'disk0:\EFI\Microsoft\Boot\bootmgfw.efi' --expect-log "1 boot option(s)"
# ESP 上的 bootmgr.scxml：多一個 state 用 <log>
o="$OUT/esp-bm-override"; rm -rf "$o"; cp -r "$m" "$o"
sed -e 's|<transition event="done" target="menu"/>|<transition event="done" target="hello"/>|' \
    -e 's|<state id="menu"\([^>]*\)>|<state id="hello"><onentry><log label="hello" expr="bootmgr from ESP"/></onentry><transition event="done" target="menu"/></state>\n  <state id="menu"\1>|' \
    "$OS/boot/scxml/bootmgr.scxml" > "$o/EFI/Zeton/bootmgr.scxml"
bm "bootmgr-override" 0 --esp "$o" "${SELF[@]}" --expect-start 'disk0:\EFI\BOOT\BOOTX64.EFI' --expect-log "[bootmgr.scxml] hello: bootmgr from ESP"

echo "全部通過：$pass 個情境（PNG 在 $OUT）"
