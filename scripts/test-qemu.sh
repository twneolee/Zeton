#!/usr/bin/env bash
# 在真的 QEMU＋EDK2 上開 Zeton，看序列埠有沒有開到 idle、硬體資訊對不對（沒有視窗，自動結束）
#   os/scripts/test-qemu.sh [情境…]     不給 = 全部
#   情境：x86_64  x86_64-max  aarch64  aarch64-dtb  aarch64-max  aarch64-gicv2  riscv64  riscv64-dtb
#         <架構>-occupied   kernel.elf 改成要求載入到不存在的位址：loader 要搬到別的地方，一樣開到 idle
#         <架構>-test_<名稱>  kernel 故意犯錯（kernel/core/selftest.cpp）：要故障，而且指得出 state
#     -dtb：QEMU 加 acpi=off，韌體改給 DTB；-max：-cpu max（打開 SMAP、PCID、PAN…）
# 先建置：os/scripts/build.sh <架構>。需求：QEMU＋EDK2 韌體
#   Ubuntu／Debian：apt install qemu-system-x86 qemu-system-arm qemu-system-misc ovmf qemu-efi-aarch64 qemu-efi-riscv64
#   macOS：brew install qemu
# 環境變數：ZETON_QEMU_TIMEOUT（秒，預設 120）；日誌留在 os/build/qemu-test/
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build/qemu-test"; mkdir -p "$OUT"
LIMIT="${ZETON_QEMU_TIMEOUT:-120}"
BREW="$(brew --prefix 2>/dev/null || echo /usr/local)/share/qemu"
fw() { for f in "$@"; do [ -f "$f" ] && { echo "$f"; return; }; done; }

KERNEL_OK='\[kern\] init complete, idle'
run() { # 情境
  local name=$1 arch=${1%%-*} log="$OUT/$1.log" esp code vars args want
  esp="$OUT/$name-esp"; rm -rf "$esp" "$log"; cp -r "$ROOT/build/$arch/esp" "$esp" 2>/dev/null || { echo "失敗 $name：沒有 build/$arch/esp"; return 1; }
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
      [ "$name" = riscv64-dtb ] && m+=,acpi=off
      args=(qemu-system-riscv64 -machine "$m,pflash0=fwc,pflash1=fwv" -device ramfb -drive "if=none,id=esp,format=raw,file=fat:rw:$esp" -device virtio-blk-pci,drive=esp)
      # ACPI：QEMU 8.x 的表格沒有寫 UART、PLIC（主控台退到 SBI）；9.x 起有。DTB 一定齊全
      want='\[plat\] console=(4 base=0x0+ irq=0|2 base=0x0*10000000 irq=[0-9]+)  irqchip=(0|4) .* clock=10000000 timer_irq=0'
      [ "$name" = riscv64-dtb ] && want='\[plat\] console=2 base=0x0*10000000 irq=10  irqchip=4 base=0x0*C000000,0x0+ irqs=(96|97)  clock=10000000 timer_irq=0' ;;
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
  "${args[@]}" -m 512M -display none -monitor none -net none -no-reboot -serial "file:$log" 2>"$OUT/$name.err" &
  local pid=$! t=0
  while kill -0 $pid 2>/dev/null && [ $t -lt $((LIMIT * 2)) ] && ! grep -aqE "$KERNEL_OK|BOOT FAILED|\[trap\]" "$log" 2>/dev/null; do sleep 0.5; t=$((t + 1)); done
  sleep 0.3; kill $pid 2>/dev/null; wait $pid 2>/dev/null
  case "$name" in
    *-test_*)
      if grep -aqE 'NOT CAUGHT' "$log" || ! grep -aqE "\\[trap\\] kernel state: ${name#*-}" "$log"; then echo "失敗 $name：沒有故障或指不出 state（$log）"; tail -n 5 "$log"; return 1; fi
      echo "通過 $name  $(grep -aE '\[trap\] (read|write|exec)' "$log" | tr -d '\r')"; return 0 ;;
    *-occupied) grep -aq 'relocating to' "$log" || { echo "失敗 $name：loader 沒有搬移"; return 1; } ;;
  esac
  if ! grep -aqE "$KERNEL_OK" "$log"; then echo "失敗 $name：沒開到 idle（$log）"; tail -n 5 "$log" "$OUT/$name.err"; return 1; fi
  if ! grep -aqE "$want" "$log"; then echo "失敗 $name：硬體資訊不對"; grep -aE '\[plat\]|platform:' "$log"; echo "  應該符合：$want"; return 1; fi
  echo "通過 $name（$((t / 2)) 秒）  $(grep -a '\[plat\]' "$log" | tr -d '\r')"
}

if [ $# -eq 0 ]; then
  set -- x86_64 x86_64-max aarch64 aarch64-dtb aarch64-max aarch64-gicv2 riscv64 riscv64-dtb
  for a in x86_64 aarch64 riscv64; do
    set -- "$@" "$a-occupied"
    for t in write_text write_rodata write_alias exec_data null guard stack; do set -- "$@" "$a-test_$t"; done
  done
fi
bad=0; skip=0
for s in "$@"; do run "$s"; case $? in 0) ;; 2) skip=$((skip + 1)) ;; *) bad=$((bad + 1)) ;; esac; done
echo "QEMU：$(($# - bad - skip)) 個通過、$bad 個失敗、$skip 個略過"
[ $bad -eq 0 ]
