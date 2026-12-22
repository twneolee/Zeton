# 在 QEMU 中用 UEFI 開機 Zeton（三個架構都走 EFI\BOOT\BOOT*.EFI → Zeton UEFI loader）
# 需求：QEMU for Windows（內含 edk2 韌體：edk2-x86_64-code.fd、edk2-aarch64-code.fd、edk2-riscv-code.fd）
#   winget install SoftwareFreedomConservancy.QEMU
#   .\scripts\run-qemu.ps1                  # x86_64（q35 + OVMF）
#   .\scripts\run-qemu.ps1 -Arch aarch64    # virt + AAVMF（cortex-a72）
#   .\scripts\run-qemu.ps1 -Arch riscv64    # virt + OpenSBI + EDK2（S-mode）
# 開機畫面在 QEMU 視窗（GOP）；loader 與 kernel 的日誌在這個主控台（序列埠）
param(
    [ValidateSet("x86_64", "aarch64", "riscv64")]
    [string]$Arch = "x86_64",
    [string]$Firmware = "",
    [string]$QemuDir = "C:\Program Files\qemu",
    [string]$Memory = "512M"
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$esp = Join-Path $root "build\$Arch\esp"
if (-not (Test-Path $esp)) { throw "找不到 $esp，請先執行 scripts\build.ps1 -Arch $Arch" }

$fw = @{ x86_64 = "edk2-x86_64-code.fd"; aarch64 = "edk2-aarch64-code.fd"; riscv64 = "edk2-riscv-code.fd" }[$Arch]
if (-not $Firmware) { $Firmware = Join-Path $QemuDir "share\$fw" }
if (-not (Test-Path $Firmware)) { throw "找不到 UEFI 韌體：$Firmware（用 -Firmware 指定路徑）" }

# ESP 目錄直接當 FAT 磁碟（virtio-blk）
$disk = @("-drive", "if=none,id=esp,format=raw,file=fat:rw:$esp", "-device", "virtio-blk-pci,drive=esp")
switch ($Arch) {
    "x86_64" {
        & qemu-system-x86_64 -machine q35 -m $Memory `
            -drive "if=pflash,format=raw,readonly=on,file=$Firmware" `
            -drive "format=raw,file=fat:rw:$esp" -serial stdio -no-reboot
    }
    "aarch64" {
        & qemu-system-aarch64 -machine virt -cpu cortex-a72 -m $Memory `
            -drive "if=pflash,format=raw,readonly=on,file=$Firmware" `
            -device ramfb -device qemu-xhci -device usb-kbd `
            @disk -serial stdio -no-reboot
    }
    "riscv64" {
        # -bios 預設是 OpenSBI；EDK2 放在 pflash 0
        & qemu-system-riscv64 -machine virt,pflash0=fw -m $Memory `
            -blockdev "node-name=fw,driver=file,filename=$Firmware,read-only=on" `
            -device ramfb -device qemu-xhci -device usb-kbd `
            @disk -serial stdio -no-reboot
    }
}
