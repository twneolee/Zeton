# 做一個 USB 開機映像（說明見 mkusb.sh、docs/實機測試.md）
#   scripts\mkusb.ps1 [-Arch x86_64]     先建好：scripts\build.ps1 -Arch x86_64。需要 node
param([string]$Arch = "x86_64")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$esp = Join-Path $root "build\$Arch\esp"
if (-not (Test-Path (Join-Path $esp "EFI"))) { throw "找不到 $esp（先執行 scripts\build.ps1 -Arch $Arch）" }
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("zeton-usb-" + [guid]::NewGuid())
try {
    Copy-Item -Recurse $esp $tmp
    New-Item -ItemType Directory (Join-Path $tmp "Zeton\logs") | Out-Null
    Set-Content -Encoding ascii (Join-Path $tmp "Zeton\logs\README.txt") "Zeton writes one log-NN.txt here for every boot."
    $out = Join-Path $root "build\$Arch\zeton-usb.img"
    node (Join-Path $root "tools\mkdisk\mkdisk.mjs") --esp $tmp -o $out --size 64
    if ($LASTEXITCODE) { throw "mkdisk 失敗" }
    Write-Host "完成：$out" -ForegroundColor Green
} finally { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
