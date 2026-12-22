#!/usr/bin/env bash
# 在 QEMU 中用 UEFI 開機 Zeton（macOS／Linux）。PowerShell 版：run-qemu.ps1
#   scripts/run-qemu.sh [x86_64|aarch64|riscv64]
# 需求：QEMU（macOS：brew install qemu；內含 edk2-*-code.fd）。韌體路徑可用 ZETON_UEFI_FW 指定。
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${1:-x86_64}"
ESP="$ROOT/build/$ARCH/esp"
[ -d "$ESP" ] || { echo "找不到 $ESP，請先執行 scripts/build.sh $ARCH"; exit 1; }
case "$ARCH" in
  x86_64) FW_NAME=edk2-x86_64-code.fd ;;
  aarch64) FW_NAME=edk2-aarch64-code.fd ;;
  riscv64) FW_NAME=edk2-riscv-code.fd ;;
  *) echo "架構：x86_64 | aarch64 | riscv64"; exit 1 ;;
esac
if [ -z "${ZETON_UEFI_FW:-}" ]; then
  for d in "$(brew --prefix 2>/dev/null || echo /usr/local)/share/qemu" /usr/share/qemu /usr/local/share/qemu; do
    [ -f "$d/$FW_NAME" ] && ZETON_UEFI_FW="$d/$FW_NAME" && break
  done
fi
[ -f "${ZETON_UEFI_FW:-}" ] || { echo "找不到 $FW_NAME（用 ZETON_UEFI_FW 指定路徑）"; exit 1; }

DISK=(-drive "if=none,id=esp,format=raw,file=fat:rw:$ESP" -device virtio-blk-pci,drive=esp)
case "$ARCH" in
  x86_64)
    exec qemu-system-x86_64 -machine q35 -m 512M -drive "if=pflash,format=raw,readonly=on,file=$ZETON_UEFI_FW" \
      -drive "format=raw,file=fat:rw:$ESP" -serial stdio -no-reboot ;;
  aarch64)
    exec qemu-system-aarch64 -machine virt -cpu cortex-a72 -m 512M -drive "if=pflash,format=raw,readonly=on,file=$ZETON_UEFI_FW" \
      -device ramfb -device qemu-xhci -device usb-kbd "${DISK[@]}" -serial stdio -no-reboot ;;
  riscv64)
    exec qemu-system-riscv64 -machine virt,pflash0=fw -m 512M -blockdev "node-name=fw,driver=file,filename=$ZETON_UEFI_FW,read-only=on" \
      -device ramfb -device qemu-xhci -device usb-kbd "${DISK[@]}" -serial stdio -no-reboot ;;
esac
