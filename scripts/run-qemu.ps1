# 在 QEMU 中開機 NovaOS（x86_64 + OVMF）
# 需求：QEMU for Windows（含 OVMF / edk2 韌體）
#   winget install SoftwareFreedomConservancy.QEMU
param(
    [string]$Ovmf = "C:\Program Files\qemu\share\edk2-x86_64-code.fd",
    [string]$Memory = "512M"
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$esp = Join-Path $root "build\x86_64\esp"

if (-not (Test-Path $esp)) { throw "找不到 $esp，請先執行 scripts\build.ps1 -Arch x86_64" }
if (-not (Test-Path $Ovmf)) { throw "找不到 OVMF 韌體：$Ovmf（用 -Ovmf 指定路徑）" }

# 序列埠輸出（kernel 日誌）直接顯示在這個主控台
qemu-system-x86_64 `
    -machine q35 -m $Memory `
    -drive "if=pflash,format=raw,readonly=on,file=$Ovmf" `
    -drive "format=raw,file=fat:rw:$esp" `
    -serial stdio `
    -no-reboot
