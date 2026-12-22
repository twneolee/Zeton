# zeton-mkdisk

把一個目錄做成可開機的磁碟映像：GPT ＋ 一個 FAT32 的 EFI 系統分割區（ESP）。零相依（Node ≥ 18），
輸出可重現（GUID、序號、時間戳固定）。支援長檔名（LFN）與小寫 8.3 名稱。

```sh
node tools/mkdisk/mkdisk.mjs --esp os/build/x86_64/esp -o zeton.img [--size 64] [--label ZETON]
node tools/mkdisk/mkdisk.mjs --esp os/build/x86_64/esp -o zeton-duet.img --duet <OpenCore>/Utilities/LegacyBoot
node tools/mkdisk/read.mjs zeton.img          # 驗證 GPT（含 CRC）、列出 ESP 內容
node --test tools/mkdisk/                    # 測試
```

## --duet：只有 BIOS 的機器也能開 UEFI 程式

裝上 OpenDuet（OpenCorePkg 的 DuetPkg 版本，BSD 授權），開機鏈：

```
BIOS INT 19h → boot0（MBR，7C00h）→ 找 GPT 的 ESP → boot1f32（ESP 開機磁區，9000h）
→ 根目錄的 boot（= bootx64，20000h：開分頁進 64 位元 → EfiLdr → DxeIpl → DxeCore）
→ BDS → \EFI\OC\OpenCore.efi
```

- boot0 寫進 MBR 前 440 bytes（磁碟簽章、保護性分割表保留）
- boot1f32 寫進 ESP 的開機磁區與備份（第 6 磁區），BPB（第 3–89 byte）保留我們的
- 根目錄放 `boot`（OpenCore 發行包的 `bootx64`）；`\EFI\OC\OpenCore.efi`（DUET 的 BDS 先找它）放 Zeton 開機管理程式
  `\EFI\Zeton\bootmgr.efi`（選單：Zeton／Windows／Linux），ESP 上沒有它時放 `\EFI\BOOT\BOOTX64.EFI`（直接開 Zeton loader）。
  不需要 OpenCore 本身
- 只需要 `boot0`、`boot1f32`、`bootx64` 三個檔；`os/scripts/mkdisk-duet.{sh,ps1}` 會自動下載 OpenCore 發行包
- `--duet os/boot/duet --duet-boot <檔案>`：改用 Zeton 自己的 boot0、boot1f32（見 `os/boot/duet/README.md`），第三段自己指定

FAT32 至少要 65525 簇，所以映像最小約 40 MiB（預設 64 MiB）。
