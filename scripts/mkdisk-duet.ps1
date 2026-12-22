# 做一顆「只有 BIOS 的機器也能開 Zeton」的硬碟映像：GPT ＋ FAT32 ESP ＋ OpenDuet（說明見 mkdisk-duet.sh）
#   .\scripts\mkdisk-duet.ps1 [-OpenCore <RELEASE.zip 或解開的目錄>]
# 沒給 -OpenCore：下載 acidanthera/OpenCorePkg 最新的 RELEASE.zip（放在 build\opencore，之後重用）。
# 先建好 x86_64：.\scripts\build.ps1 -Arch x86_64。需要 node。
param([string]$OpenCore = $env:ZETON_OPENCORE, [string]$Out = "")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$esp = Join-Path $root "build\x86_64\esp"
if (-not $Out) { $Out = Join-Path $root "build\x86_64\zeton-duet.img" }
if (-not (Test-Path (Join-Path $esp "EFI\BOOT\BOOTX64.EFI"))) { throw "找不到 $esp（先執行 scripts\build.ps1 -Arch x86_64）" }

$cache = Join-Path $root "build\opencore"
if (-not $OpenCore) {
    $pkg = Join-Path $cache "pkg"
    if (-not (Test-Path $pkg)) {
        New-Item -ItemType Directory -Force $cache | Out-Null
        $rel = Invoke-RestMethod "https://api.github.com/repos/acidanthera/OpenCorePkg/releases/latest"
        $asset = $rel.assets | Where-Object { $_.name -like "*RELEASE.zip" } | Select-Object -First 1
        if (-not $asset) { throw "找不到 OpenCore 的 RELEASE.zip（可以手動下載後用 -OpenCore 傳入）" }
        Write-Host "下載 $($asset.browser_download_url)"
        $zip = Join-Path $cache "OpenCore.zip"
        Invoke-WebRequest $asset.browser_download_url -OutFile $zip
        Expand-Archive $zip -DestinationPath $pkg -Force
    }
    $OpenCore = $pkg
} elseif (Test-Path $OpenCore -PathType Leaf) {
    $dst = Join-Path $cache "zip"
    if (Test-Path $dst) { Remove-Item -Recurse -Force $dst }
    Expand-Archive $OpenCore -DestinationPath $dst -Force
    $OpenCore = $dst
}
$legacy = Get-ChildItem $OpenCore -Recurse -Directory -Filter LegacyBoot | Select-Object -First 1
if (-not $legacy) { throw "$OpenCore 裡沒有 Utilities\LegacyBoot" }

node (Join-Path $root "..\tools\mkdisk\mkdisk.mjs") --esp $esp -o $Out --size 64 --duet $legacy.FullName
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
