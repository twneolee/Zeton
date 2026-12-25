#!/usr/bin/env bash
# 在 Bochs 上開 Zeton x86_64：QEMU 的模擬 CPU 沒有 PCID，Bochs 有。看 z-init 的檢查全過，而且真的用了 PCID
#   scripts/test-bochs.sh [CPU 型號…]   不給 = corei7_haswell_4770（有 PCID、SMEP、INVPCID）和 corei7_skylake_x（再加 SMAP）
# Bochs 會檢查 CR3、CR4 的規則，但它的 TLB 不分編號：「該清沒清」它抓不到，那要靠 kernel/test/host/object_test.cpp 和實機
# 不經過 UEFI loader：tools/mkbochs/mkmultiboot.py 代替它，由 GRUB 開機
# 先建置：scripts/build.sh x86_64。需求（Ubuntu／Debian）：apt install bochs bochs-x grub-pc-bin grub-common xorriso mtools seabios xvfb
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; OUT="$ROOT/build/bochs-test"; mkdir -p "$OUT/iso/boot/grub"; cd "$OUT"
for t in bochs grub-mkrescue xorriso xvfb-run python3; do command -v $t >/dev/null || { echo "略過：沒有 $t"; exit 2; }; done
HZ=100000000   # Bochs 照指令數計時：一條指令 = 一次 TSC，所以 z-init 印的 ns 除以 10 就是指令數
CHECKS=$(sed -n 's/^CHECKS=\([0-9]*\).*/\1/p' "$ROOT/scripts/test-qemu.sh")
python3 "$ROOT/tools/mkbochs/mkmultiboot.py" "$ROOT/build/x86_64/image" iso/boot/zeton.mb 256 $HZ || exit 1
printf 'set timeout=0\nmenuentry Zeton {\n  multiboot /boot/zeton.mb\n  boot\n}\n' > iso/boot/grub/grub.cfg
grub-mkrescue -d /usr/lib/grub/i386-pc -o zeton.iso iso >grub.txt 2>&1 || { echo "失敗：做不出 ISO（$OUT/grub.txt）"; exit 1; }
[ $# -gt 0 ] || set -- corei7_haswell_4770 corei7_skylake_x
bad=0
for cpu in "$@"; do
  log="$OUT/$cpu.log"; rm -f "$log"
  cat > "$cpu.rc" <<E2
display_library: x
megs: 256
romimage: file=/usr/share/seabios/bios-256k.bin
vgaromimage: file=/usr/share/seabios/vgabios-stdvga.bin
cpu: model=$cpu, count=1, ips=$HZ, reset_on_triple_fault=0
clock: sync=none
ata0-master: type=cdrom, path=zeton.iso, status=inserted
boot: cdrom
com1: enabled=1, mode=file, dev=$log
log: $cpu-bochs.txt
panic: action=fatal
E2
  echo c | xvfb-run -a bochs -q -f "$cpu.rc" >"$cpu-out.txt" 2>&1 &
  pid=$!; t=0
  while kill -0 $pid 2>/dev/null && [ $t -lt 180 ] && ! grep -aqE '\[z-init\] (all ok|FAILED)|DEGRADED|\[kern\] halted' "$log" 2>/dev/null; do sleep 1; t=$((t + 1)); done
  sleep 1; pkill -f "^bochs-bin .*-f $cpu.rc"; wait $pid 2>/dev/null
  LC_ALL=C sed -i $'s/^.*\r\x1b\\[K//' "$log" # 和 test-qemu.sh 一樣：z-debugd 印日誌以前會清掉提示字
  if grep -aq '\[z-init\] all ok' "$log" && [ "$(grep -acE '^ok [0-9]+ - ' "$log")" -eq "$CHECKS" ] && ! grep -aq '^not ok' "$log" && grep -aq 'address space ids: 12 bits' "$log"; then
    echo "通過 $cpu（$t 秒）$(grep -a 'ipc .*fast' "$log" | tr -d '\r' | sed 's/.*ipc \(.*\) 10000.* \([0-9]*\) ns.*/  \1 來回 \2/' | awk '{$NF=$NF/10 " 條指令"; printf " %s", $0}')"
  else echo "失敗 $cpu（$log）"; tail -n 6 "$log" "$cpu-bochs.txt"; bad=1; fi
done
exit $bad
