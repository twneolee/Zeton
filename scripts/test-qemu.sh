#!/usr/bin/env bash
# 在真的 QEMU＋EDK2 上開 Zeton，看序列埠有沒有開到 idle、硬體資訊對不對（沒有視窗，自動結束）
#   scripts/test-qemu.sh [情境…]     不給 = 全部
#   情境：x86_64  x86_64-max  aarch64  aarch64-dtb  aarch64-max  aarch64-gicv2  riscv64  riscv64-dtb  riscv64-dtb-smp
#         開到 idle 以後再看兩件事：QEMU 幾乎不用 CPU（真的睡了，只在 Linux 量）；序列埠送一個字，z-debugd 會印出來
#         <架構>-occupied   kernel.elf 改成要求載入到不存在的位址：loader 要搬到別的地方，一樣開到 idle
#         <架構>-test_<名稱>  kernel 故意犯錯（kernel/core/selftest.cpp）：要故障，而且指得出 state
#         <架構>-caps         在真的 RAM 上切、複製、撤銷權能（kernel/core/selftest.cpp 的 test_caps）
#         <架構>-noinit       沒有 z-init.elf：進 degraded，其他照常
#         <架構>-stress       服務重啟 1000 次、<invoke> 1000 次、在隨機的位置弄死主 z-init 300 次（平常是 50、50、20）
#         <架構>-bothdead     主、備 z-init 都死：kernel 印出兩隻的故障、停住（出貨版重開機）
#         <架構>-chart        開機檔換一份 z-demo.scxml：用新的；-badchart：缺了程式要的 state，退回內建的；-badxml：services.xml 壞掉，用內建清單
#         <架構>-many         清單放到 66 支：64 支都起得來，多的 2 支說滿了；原本的排在最後面，編號超過 32 也要一樣對
#         <架構>-initchart    z-init 自己的兩張圖換成開機檔的；-badinit：換成壞掉的，要退回內建的
#         <架構>-nokernelchart、-badkernelchart   開機檔沒有 kernel.scxml、讀不懂：用映像裡內建的，一樣開到 idle
#     init 會從使用者空間印出「ok 編號 - 名稱」，正常開機的情境都要全部通過
#         x86_64-usblog、x86_64-usblog-crash、x86_64-usblog-noserial   用 mkusb.sh 的映像從 USB 開機（docs/實機測試.md）：20 秒後自己重開機，
#             loader 把日誌寫進隨身碟；-crash 是 kernel 故意讀空指標；-noserial 是沒有序列埠的 PC。最後從映像裡把日誌讀出來檢查
#         <架構>-gdb          用真的 gdb 接上 z-debugd 除錯 z-demo（scripts/test-gdb.py）：停在某一行、單步、開著一分鐘、不說再見就關掉
#         x86_64-keyboard     鍵盤和螢幕上的 z-shell（scripts/test-keyboard.py，要 numpy）
#         <架構>-shell        從序列埠用 z-shell（scripts/test-shell.py；單獨跑不加 --quick 時 gdb 進出 100 次）
#         <架構>-disk         從 virtio 磁碟（GPT＋FAT32）開機、讀檔、重設磁碟、弄死驅動、換一顆磁碟；每個架構三種傳輸（scripts/test-disk.py）
#     -dtb：QEMU 加 acpi=off，韌體改給 DTB；-max：-cpu max（打開 SMAP、PAN…；TCG 沒有 PCID，那要跑 scripts/test-bochs.sh）
# 先建置：scripts/build.sh <架構>。需求：QEMU＋EDK2 韌體
#   Ubuntu／Debian：apt install qemu-system-x86 qemu-system-arm qemu-system-misc ovmf qemu-efi-aarch64 qemu-efi-riscv64
#   macOS：brew install qemu
# 出貨版（build.sh <架構> release）：第一個參數寫 --release，跑同一套，只少了 -gdb（出貨版不能改程式頁）；另外檢查核心裡沒有 bdm、trace、命令信箱
# 環境變數：ZETON_QEMU_TIMEOUT（秒，預設 120）；日誌留在 build/qemu-test/
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ "${1:-}" = --release ] && { export ZETON_RELEASE=1; shift; }
REL="${ZETON_RELEASE:+release-}"
OUT="$ROOT/build/${REL}qemu-test"; mkdir -p "$OUT"
LIMIT="${ZETON_QEMU_TIMEOUT:-120}"
BREW="$(brew --prefix 2>/dev/null || echo /usr/local)/share/qemu"
fw() { for f in "$@"; do [ -f "$f" ] && { echo "$f"; return; }; done; }

KERNEL_OK='\[kern\] init complete, idle'
CHECKS=98   # z-init 總共檢查幾項：少一項也算失敗（可能是半路換人時漏掉的）
run() { # 情境
  local name=$1 arch=${1%%-*} log="$OUT/$1.log" esp code vars args want
  esp="$OUT/$name-esp"; rm -rf "$esp" "$log"; cp -r "$ROOT/build/$REL$arch/esp" "$esp" 2>/dev/null || { echo "失敗 $name：沒有 build/$REL$arch/esp"; return 1; }
  case "$name" in
    *-occupied) python3 - "$esp/Zeton/kernel.elf" <<'PY' || return 1
import struct, sys
f = sys.argv[1]; b = bytearray(open(f, 'rb').read()); d = 1 << 45   # 32 TiB：一定沒有 RAM
struct.pack_into('<Q', b, 24, struct.unpack_from('<Q', b, 24)[0] + d)
o, n = struct.unpack_from('<Q', b, 32)[0], struct.unpack_from('<H', b, 56)[0]
for i in range(n):
    p = o + 56 * i
    if struct.unpack_from('<I', b, p)[0] == 1: struct.pack_into('<Q', b, p + 24, struct.unpack_from('<Q', b, p + 24)[0] + d)
open(f, 'wb').write(b)
PY
      ;;
    *-test_*) local st=${name#*-}
      printf '%s' '<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" name="kernel" initial="'"$st"'"><state id="'"$st"'"><transition event="done" target="idle"/></state><state id="idle"/></scxml>' > "$esp/Zeton/modules/kernel.scxml" ;;
    *-noinit) rm "$esp/Zeton/z-init.elf" ;;
    *-stress) echo 1 > "$esp/Zeton/services/stress" ;;
    *-bothdead) echo 1 > "$esp/Zeton/services/die" ;;
    *-many) python3 - "$esp/Zeton" <<'PY' || return 1
import re, sys
d = sys.argv[1] + '/services'; elf = open(d + '/z-echo.elf', 'rb').read()
x = sys.argv[1] + '/services.xml'; s = open(x, encoding='utf-8').read()
def make(n):
    n = 'z-m%03d' % n
    open('%s/%s.elf' % (d, n), 'wb').write(elf.replace(b'z-echo\0', n.encode() + b'\0'))
    return '  <service name="%s" priority="20"/>\n' % n
have = len(re.findall(r'^  <service ', s, re.M)); at = s.index('  <service name="z-debugd"'); end = s.index('</services>')
open(x, 'w', encoding='utf-8').write(s[:at] + ''.join(make(i) for i in range(64 - have)) + s[at:end] + make(900) + make(901) + s[end:])
PY
      ;;
    *-chart) sed 's/label="pong"/label="replaced chart"/' "$ROOT/services/demo/z-demo.scxml" > "$esp/Zeton/services/z-demo.scxml" ;;
    *-badchart) sed 's/<state id="crash"\/>//; s/<transition event="crash" target="crash"\/>//' "$ROOT/services/demo/z-demo.scxml" > "$esp/Zeton/services/z-demo.scxml" ;;
    *-initchart) for c in z-init z-service; do sed 's/<!-- .* -->//' "$ROOT/services/init/$c.scxml" | sed '/^<!--/,/-->/d' > "$esp/Zeton/services/$c.scxml"; done ;;
    *-badinit) echo '<scxml version="1.0" name="z-init" initial="boot"><state id="boot"/>' > "$esp/Zeton/services/z-init.scxml"
      sed 's/"held"/"kept"/g' "$ROOT/services/init/z-service.scxml" > "$esp/Zeton/services/z-service.scxml" ;;
    *-badxml) echo '<services version="1"><service name="z-demo" ' > "$esp/Zeton/services.xml" ;;
    *-nokernelchart) rm "$esp/Zeton/modules/kernel.scxml" ;;
    *-badkernelchart) echo '<scxml name="kernel" initial="nowhere"><state id="console">' > "$esp/Zeton/modules/kernel.scxml" ;;
    *-caps) python3 - "$esp/Zeton/modules/kernel.scxml" <<'PY' || return 1
import re, sys
f = sys.argv[1]; s = open(f, encoding='utf-8').read()
s, n = re.subn(r'(<state id="ipc">.*?target=")statemap(".*?</state>)', r'\1test_caps\2\n  <state id="test_caps"><transition event="done" target="statemap"/></state>', s, count=1, flags=re.S)
assert n == 1
open(f, 'w', encoding='utf-8').write(s)
PY
      ;;
  esac
  case "$arch" in
    x86_64)
      code=$(fw /usr/share/OVMF/OVMF_CODE_4M.fd "$BREW/edk2-x86_64-code.fd"); vars=$(fw /usr/share/OVMF/OVMF_VARS_4M.fd "$BREW/edk2-i386-vars.fd")
      args=(qemu-system-x86_64 -machine q35 -drive "format=raw,file=fat:rw:$esp")
      [ "$name" = x86_64-max ] && args+=(-cpu max)
      want='\[plat\] console=1 base=0x0*3F8 irq=4  irqchip=1 base=0x0*FEE00000,0x0*FEC00000 irqs=0  clock=[1-9][0-9]{7,} timer_irq=0' ;;
    aarch64)
      code=$(fw /usr/share/AAVMF/AAVMF_CODE.no-secboot.fd /usr/share/AAVMF/AAVMF_CODE.fd "$BREW/edk2-aarch64-code.fd"); vars=$(fw /usr/share/AAVMF/AAVMF_VARS.fd "$BREW/edk2-arm-vars.fd")
      local m=virt cpu=cortex-a72 chip=3 b1=80A0000
      case "$name" in *-gicv2) m+=,gic-version=2; chip=2; b1=8010000 ;; *) m+=,gic-version=3 ;; esac
      case "$name" in *-dtb) m+=,acpi=off ;; *-max) cpu=max ;; esac
      args=(qemu-system-aarch64 -machine "$m" -cpu "$cpu" -device ramfb -drive "if=none,id=esp,format=raw,file=fat:rw:$esp" -device virtio-blk-pci,drive=esp)
      want="\\[plat\\] console=3 base=0x0*9000000 irq=33  irqchip=$chip base=0x0*8000000,0x0*$b1 irqs=0  clock=[1-9][0-9]{6,} timer_irq=27" ;;
    riscv64)
      code=$(fw /usr/share/qemu-efi-riscv64/RISCV_VIRT_CODE.fd "$BREW/edk2-riscv-code.fd"); vars=$(fw /usr/share/qemu-efi-riscv64/RISCV_VIRT_VARS.fd "$BREW/edk2-riscv-vars.fd")
      local m=virt
      case "$name" in riscv64-dtb*) m+=,acpi=off ;; esac
      args=(qemu-system-riscv64 -machine "$m,pflash0=fwc,pflash1=fwv" -device ramfb -drive "if=none,id=esp,format=raw,file=fat:rw:$esp" -device virtio-blk-pci,drive=esp)
      # ACPI：QEMU 8.x 的表格沒有寫 UART、PLIC（主控台退到 SBI）；9.x 起有。DTB 一定齊全
      want='\[plat\] console=(4 base=0x0+ irq=0|2 base=0x0*10000000 irq=[0-9]+)  irqchip=(0|4) .* clock=10000000 timer_irq=0'
      [ "$name" = riscv64-dtb-smp ] && args+=(-smp 4)
      case "$name" in riscv64-dtb*) want='\[plat\] console=2 base=0x0*10000000 irq=10  irqchip=4 base=0x0*C000000,0x0+ irqs=(96|97)  clock=10000000 timer_irq=0' ;; esac ;;
    *) echo "沒有這個情境：$name"; return 1 ;;
  esac
  [ -n "$code" ] && [ -n "$vars" ] || { echo "略過 $name：找不到 EDK2 韌體"; return 2; }
  command -v "${args[0]}" >/dev/null || { echo "略過 $name：沒有 ${args[0]}"; return 2; }
  cp "$vars" "$OUT/$name-vars.fd"; chmod u+w "$OUT/$name-vars.fd"
  if [ "$arch" = riscv64 ]; then
    args+=(-blockdev "node-name=fwc,driver=file,filename=$code,read-only=on" -blockdev "node-name=fwv,driver=file,filename=$OUT/$name-vars.fd")
  else
    args+=(-drive "if=pflash,format=raw,readonly=on,file=$code" -drive "if=pflash,format=raw,file=$OUT/$name-vars.fd")
  fi
  rm -f "$OUT/$name.in"; mkfifo "$OUT/$name.in"; exec 9<>"$OUT/$name.in"   # 序列埠輸入
  "${args[@]}" -m 512M -display none -monitor none -net none -no-reboot -chardev "file,id=ser,path=$log,input-path=$OUT/$name.in" -serial chardev:ser 2>"$OUT/$name.err" &
  local pid=$! t=0 done_re="$KERNEL_OK|BOOT FAILED|\[trap\]|\[irq\] no "
  local limit=$LIMIT init_done='\[z-init\] (all ok|FAILED)|DEGRADED|\[z-init\] #[01] .*cannot start'
  case "$name" in *-bothdead) init_done='\[kern\] halted' ;; *-stress) limit=$((LIMIT * 4)) ;; esac
  local up=$KERNEL_OK; case "$name" in *-noinit) up='DEGRADED: '; done_re="$up|$done_re" ;; esac # 沒有 z-init：停在 degraded
  while kill -0 $pid 2>/dev/null && [ $t -lt $((limit * 2)) ] && ! grep -aqE "$done_re" "$log" 2>/dev/null; do sleep 0.5; t=$((t + 1)); done
  # 核心說 idle 時 z-init 還在做驗收（它在等服務，CPU 有空）：等它做完。kernel 自己停掉的情境不用等
  case "$name" in *-test_*) ;; *)
    while kill -0 $pid 2>/dev/null && [ $t -lt $((limit * 2)) ] && grep -aqE "$KERNEL_OK" "$log" && ! grep -aqE "$init_done" "$log"; do sleep 0.5; t=$((t + 1)); done ;; esac
  sleep 0.3
  local busy="" keys=skip
  case "$name" in *-test_*) ;; *)
    if grep -aqE "$up" "$log" && kill -0 $pid 2>/dev/null; then
      if [ -r "/proc/$pid/stat" ]; then # 睡著時 2 秒內用掉的 CPU 時間（單位 1/100 秒）
        local a b; a=$(awk '{print $14+$15}' "/proc/$pid/stat"); sleep 2; b=$(awk '{print $14+$15}' "/proc/$pid/stat"); busy=$(((b - a) / 2))
      fi
      case "$name" in *-noinit|*-bothdead) ;; *) if ! grep -aqE 'console=4' "$log"; then # SBI 主控台沒有中斷
        # 按兩次：第一次之後中斷線要重新放開，第二次才會來。z-debugd 交給 z-shell，打的字出現在提示字後面
        local ch code; keys=ok
        for ch in x:x y:xy; do
          code=${ch#*:}; printf %s "${ch%:*}" >&9
          local got=""
          for _ in 1 2 3 4 5 6 7 8 9 10; do
            sleep 0.2
            grep -aq "zeton> $code\$" "$log" && { got=1; break; }
          done
          [ -n "$got" ] || keys=bad
        done
      fi ;; esac
    fi ;;
  esac
  local gone=""; kill -0 $pid 2>/dev/null || gone=1 # 出貨版兩隻 z-init 都死會重開機，QEMU 加了 -no-reboot 就結束
  kill $pid 2>/dev/null; wait $pid 2>/dev/null; exec 9>&-; rm -f "$OUT/$name.in"
  [ -f "$log" ] && LC_ALL=C sed -i.raw $'s/^.*\r\x1b\\[K//' "$log" && rm -f "$log.raw" # z-debugd 要印日誌時會先清掉提示字：和螢幕上看到的一樣
  case "$name" in
    *-test_*)
      if grep -aqE 'NOT CAUGHT' "$log" || ! grep -aqE "\\[trap\\] kernel state: ${name#*-}" "$log"; then echo "失敗 $name：沒有故障或指不出 state（$log）"; tail -n 5 "$log"; return 1; fi
      # 犯錯的指令就寫在 state 裡的，出錯的位址也要指得到它
      case "$name" in *-test_write_*|*-test_null|*-test_guard) grep -aqE "\\[trap\\] pc .* -> kernel\\.${name#*-} " "$log" || { echo "失敗 $name：出錯的位址不在那個 state 裡（$log）"; return 1; } ;; esac
      echo "通過 $name  $(grep -aE '\[trap\] (read|write|exec)' "$log" | tr -d '\r')"; return 0 ;;
    *-noinit) grep -aq 'z-init.elf not found' "$log" && grep -aq 'DEGRADED' "$log" || { echo "失敗 $name：沒有進 degraded"; return 1; } ;;
    *-caps) grep -aq '\[selftest\] caps ok' "$log" || { echo "失敗 $name"; grep -a 'selftest' "$log"; return 1; } ;;
    *-occupied) grep -aq 'relocating to' "$log" || { echo "失敗 $name：loader 沒有搬移"; return 1; } ;;
  esac
  case "$name" in
    *-bothdead) grep -aq 'z-init is gone' "$log" && { [ -n "$REL" ] && [ -n "$gone" ] || grep -aq '\[kern\] halted' "$log"; } && [ "$(grep -ac '\[fault\] thread .*exec\|\[fault\] thread .*write' "$log")" -ge 2 ] || { echo "失敗 $name：兩隻 z-init 都死了，kernel 沒有停住（出貨版：重開機）或沒印出原因"; tail -n 8 "$log"; return 1; } ;;
    *-chart) grep -aq 'z-demo chart: replaced' "$log" && grep -aq '\[z-demo\] replaced chart' "$log" || { echo "失敗 $name：沒有用替換的圖"; return 1; } ;;
    *-many) grep -aq '\[z-init\] 64 services' "$log" && grep -aq 'only 64 services fit; the last 2 are left out' "$log" && ! grep -aq 'z-m900' <(grep -a '^\[z-init\]' "$log") && ! grep -aq 'z-m0.*\(fault\|refused\|no memory\)' "$log" || { echo "失敗 $name：應該是 64 支都起得來、多的 2 支說滿了"; return 1; } ;;
    *-badchart) grep -aq 'z-demo chart: built-in (missing state: crash)' "$log" || { echo "失敗 $name：缺 state 的圖應該退回內建的"; return 1; } ;;
    *-initchart) grep -aq 'using services/z-init.scxml' "$log" && grep -aq 'using services/z-service.scxml' "$log" || { echo "失敗 $name：z-init 沒有用替換的圖"; return 1; } ;;
    *-badinit) grep -aq 'services/z-init.scxml: .*built-in' "$log" && grep -aq 'services/z-service.scxml: missing state: held; using the built-in' "$log" || { echo "失敗 $name：壞掉的圖應該退回內建的"; return 1; } ;;
    *-badxml) grep -aq 'services.xml: .*built-in list' "$log" || { echo "失敗 $name：壞掉的 services.xml 應該改用內建的"; return 1; } ;;
    *-nokernelchart) grep -aq 'kernel.scxml: not in the boot files; using the built-in one' "$log" || { echo "失敗 $name：應該用內建的 kernel.scxml"; return 1; } ;;
    *-badkernelchart) grep -aqE 'kernel.scxml: .+; using the built-in one' "$log" || { echo "失敗 $name：壞掉的 kernel.scxml 應該改用內建的"; return 1; } ;;
    *-stress) grep -aq 'restarted z-demo 1000 times' "$log" && grep -aq 'random point 300 times' "$log" || { echo "失敗 $name：次數不對"; tail -n 5 "$log"; return 1; } ;;
  esac
  if ! grep -aqE "$up" "$log"; then echo "失敗 $name：沒開到 idle（$log）"; tail -n 5 "$log" "$OUT/$name.err"; return 1; fi
  case "$name" in *-noinit) ;; *)
    if ! grep -aq '\[z-init\] all ok' "$log" || grep -aqE '^not ok|WARNING: running without a standby' "$log" || [ "$(grep -acE '^ok [0-9]+ - ' "$log")" -ne $CHECKS ]; then echo "失敗 $name：init 的自我檢查沒有全過（$log）"; grep -aE '^not ok|WARNING|init' "$log" | tail -n 5; return 1; fi ;;
  esac
  case "$name" in # 找到幾個裝置：只有 ACPI 的 ARM、RISC-V 找不到（階段二 §8.2）
    x86_64*|*-dtb*) grep -aqE '\[z-init\] [1-9][0-9]* devices' "$log" || [ "${name#*-}" = noinit ] || { echo "失敗 $name：一個裝置都沒找到"; return 1; } ;; esac
  if ! grep -aqE "$want" "$log"; then echo "失敗 $name：硬體資訊不對"; grep -aE '\[plat\]|platform:' "$log"; echo "  應該符合：$want"; return 1; fi
  [ $keys = bad ] && { echo "失敗 $name：按鍵的中斷沒有走到 z-debugd 或 z-init"; return 1; }
  [ -n "$busy" ] && [ "$busy" -gt 25 ] && { echo "失敗 $name：idle 時還用掉 $busy% CPU，沒有真的睡"; return 1; }
  echo "通過 $name（$((t / 2)) 秒，idle ${busy:-?}% CPU，按鍵 $keys）$(grep -a "us, longest" "$log" | tr -d "\r" | sed "s/.*selftest\]/ /")  $(grep -a '\[plat\]' "$log" | tr -d '\r')"
}

usblog() { # 情境：真的重開機兩次（正常那個）或一次，不能用 run 的 -no-reboot
  local name=$1 d="$OUT/$1" code vars LIMIT=$((LIMIT + 120)) log="$OUT/$1.log" ser="file:$OUT/$1.log"; [ "$name" = x86_64-usblog-noserial ] && ser=none; rm -rf "$d"; mkdir -p "$d"
  code=$(fw /usr/share/OVMF/OVMF_CODE_4M.fd "$BREW/edk2-x86_64-code.fd"); vars=$(fw /usr/share/OVMF/OVMF_VARS_4M.fd "$BREW/edk2-i386-vars.fd")
  [ -n "$code" ] && [ -n "$vars" ] && command -v node >/dev/null || { echo "略過 $name：沒有 EDK2 韌體或 node"; return 2; }
  if [ "$name" = x86_64-usblog-crash ]; then # 映像裡的 kernel.scxml 換成會故障的
    cp -r "$ROOT/build/${REL}x86_64/esp" "$d/esp"; mkdir "$d/esp/Zeton/logs"; echo > "$d/esp/Zeton/logs/README.txt"
    printf '%s' '<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" name="kernel" initial="test_null"><state id="test_null"/></scxml>' > "$d/esp/Zeton/modules/kernel.scxml"
    node "$ROOT/tools/mkdisk/mkdisk.mjs" --esp "$d/esp" -o "$d/usb.img" --size 64 >/dev/null
  else "$ROOT/scripts/mkusb.sh" x86_64 "$d/usb.img" >/dev/null; fi || { echo "失敗 $name：做不出映像"; return 1; }
  cp "$vars" "$d/vars.fd"; chmod u+w "$d/vars.fd"; rm -f "$log"
  qemu-system-x86_64 -machine q35 -m 1G -display none -monitor "unix:$d/mon,server,nowait" -gdb "unix:$d/gdb,server,nowait" -net none -device qemu-xhci -drive "if=none,id=usb,format=raw,file=$d/usb.img" -device usb-storage,drive=usb,bootindex=0 \
    -drive "if=pflash,format=raw,readonly=on,file=$code" -drive "if=pflash,format=raw,file=$d/vars.fd" -serial "$ser" 2>"$d/err" &
  local pid=$! t=0
  [ "$name" = x86_64-usblog ] && python3 "$ROOT/scripts/test-usblog.py" "$d" "$log" "$LIMIT" > "$d/py" 2>&1 &
  local py=$!
  while kill -0 $pid 2>/dev/null && [ $t -lt "$LIMIT" ] && ! grep -aqE 'Zeton log \(x86_64\): (boot|the) ' "$d/usb.img"; do sleep 1; t=$((t + 1)); done
  wait $py; local pok=$?
  sleep 3; kill $pid 2>/dev/null; wait $pid 2>/dev/null
  [ "$name" != x86_64-usblog ] || [ $pok = 0 ] || { echo "失敗 $name：$(tail -1 "$d/py")"; return 1; }
  node --input-type=module -e "
    import { readFileSync, writeFileSync } from 'node:fs';
    const { readDisk, walk } = await import('$ROOT/tools/mkdisk/read.mjs');
    const f = walk(readDisk(new Uint8Array(readFileSync('$d/usb.img'))).fs.root).filter((x) => /logs\\/log-/i.test(x.path));
    if (!walk(readDisk(new Uint8Array(readFileSync('$d/usb.img'))).fs.root).some((x) => /logs\\/ldr-00/i.test(x.path) && Buffer.from(x.node.data).includes('written before starting the kernel'))) { console.log('沒有 ldr-00.txt'); process.exit(1); }
    if (f.length !== 1) { console.log('隨身碟裡有 ' + f.length + ' 個日誌'); process.exit(1); }
    writeFileSync('$d/log-00.txt', f[0].node.data);" || { echo "失敗 $name（$t 秒，$log）"; tail -n 5 "$log" 2>/dev/null; return 1; }
  local want=('kernel.elf:' '\[mm\]|\[trap\]' 'the firmware handed over by itself|the watchdog went on without it') w
  if [ "$name" = x86_64-usblog-crash ]; then want+=('stopped with an error' '\[trap\] kernel state: test_null' 'restarting in 20 s'); else want+=('boot finished' 'showing the whole log' '0x0000000010200000  boot-files' "ok $CHECKS - " '\[z-init\] all ok' 'init complete, idle'); fi
  for w in "${want[@]}"; do grep -aqE "$w" "$d/log-00.txt" || { echo "失敗 $name：日誌裡沒有「$w」（$d/log-00.txt）"; return 1; }; done
  echo "通過 $name（$t 秒）隨身碟裡的日誌 $(wc -l < "$d/log-00.txt") 行：$(head -1 "$d/log-00.txt" | tr -d '\r')"
}

debug() { # 情境
  command -v gdb-multiarch >/dev/null || command -v gdb >/dev/null || { echo "略過 $1：沒有 gdb"; return 2; }
  local out; out=$(python3 "$ROOT/scripts/test-gdb.py" "${1%%-*}") || { echo "失敗 $1"; echo "$out" | tail -n 40; return 1; }
  echo "通過 $1（真的 gdb，$(echo "$out" | grep -c '^  ') 段）"
}

shell() { # 情境：從序列埠用 z-shell
  local out; out=$(python3 "$ROOT/scripts/test-shell.py" "${1%%-*}" --quick ${REL:+--release}) || { echo "失敗 $1"; echo "$out" | tail -n 40; return 1; }
  echo "通過 $1（z-shell，$(echo "$out" | grep -c '^  ') 段）"
}

keyboard() { # 情境：鍵盤（virtio、PS/2）和螢幕上的 z-shell
  local out; out=$(python3 "$ROOT/scripts/test-keyboard.py" ${REL:+--release}) || { echo "失敗 $1"; echo "$out" | tail -n 60; return 1; }
  echo "通過 $1（鍵盤，$(($(echo "$out" | grep -c '^  ') - 1)) 段）"
}

disk() { # 情境：從 virtio 磁碟開機、讀檔、重設、換一顆
  command -v node >/dev/null || { echo "略過 $1：沒有 node"; return 2; }
  local out; out=$(python3 "$ROOT/scripts/test-disk.py" "${1%%-*}" ${REL:+--release}) || { echo "失敗 $1"; echo "$out" | tail -n 40; return 1; }
  echo "通過 $1（$(echo "$out" | grep -c '：通過') 種傳輸）"
}

if [ $# -eq 0 ]; then
  set -- x86_64 x86_64-max aarch64 aarch64-dtb aarch64-max aarch64-gicv2 riscv64 riscv64-dtb riscv64-dtb-smp
  for a in x86_64 aarch64 riscv64; do
    set -- "$@" "$a-occupied" "$a-caps" "$a-noinit" "$a-stress" "$a-bothdead" "$a-chart" "$a-badchart" "$a-badxml" "$a-many" "$a-initchart" "$a-badinit" "$a-nokernelchart" "$a-badkernelchart"
    for t in write_text write_rodata write_alias exec_data null guard stack illegal helper; do set -- "$@" "$a-test_$t"; done
  done
  [ -n "$REL" ] || set -- "$@" x86_64-gdb aarch64-gdb riscv64-gdb
  set -- "$@" x86_64-shell aarch64-shell riscv64-shell x86_64-keyboard x86_64-disk aarch64-disk riscv64-disk
  set -- "$@" x86_64-usblog x86_64-usblog-crash x86_64-usblog-noserial
fi
bad=0; skip=0
if [ -n "$REL" ]; then # 編譯時就拿掉，不是用設定關掉
  for a in x86_64 aarch64 riscv64; do
    k="$ROOT/build/$REL$a"; [ -f "$k/kernel.elf" ] || continue
    if grep -aqE 'bdm\.|N5zeton5trace|N5zeton3abi8HostMail|host\.command' "$k/kernel.elf" || grep -q '<invoke' "$k/esp/Zeton/modules/kernel.scxml" || ! grep -q 'kernel' "$k/kernel.statemap.txt"; then echo "失敗 出貨版 $a：核心裡還有 bdm、trace 或命令信箱"; bad=$((bad + 1)); fi
  done
fi
for s in "$@"; do case "$s" in *-usblog*) usblog "$s" ;; *-gdb) debug "$s" ;; *-shell) shell "$s" ;; *-keyboard) keyboard "$s" ;; *-disk) disk "$s" ;; *) run "$s" ;; esac; case $? in 0) ;; 2) skip=$((skip + 1)) ;; *) bad=$((bad + 1)) ;; esac; done
echo "QEMU${REL:+（出貨版）}：$(($# - bad - skip)) 個通過、$bad 個失敗、$skip 個略過"
[ $bad -eq 0 ]
