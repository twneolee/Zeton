# Zeton 建置（Windows / PowerShell）
# 需求：LLVM（clang、clang++、lld-link、ld.lld 在 PATH）、CMake、Ninja
#   winget install LLVM.LLVM Kitware.CMake Ninja-build.Ninja
param(
    [string]$Arch = "x86_64",
    [switch]$Clean,
    [switch]$Release   # 出貨版，在 build\release-<Arch>
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root $(if ($Release) { "build\release-$Arch" } else { "build\$Arch" })   # 每個架構各自一個建置目錄

if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }

cmake -S $root -B $build -G Ninja `
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang `
    -DZETON_ARCH=$Arch "-DZETON_RELEASE=$(if ($Release) { 'ON' } else { 'OFF' })"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build $build
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Arch -eq "x86_64") { Write-Host "`n完成：$build\esp（scripts\run-qemu.ps1 開機）" -ForegroundColor Green }
else { Write-Host "`n完成：$build\image（模擬器：cd ..\emulator; npm start →「載入 Zeton」）" -ForegroundColor Green }
