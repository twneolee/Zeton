# Zeton DUET（在只有 BIOS 的機器上建出 UEFI 環境，再開 Zeton UEFI loader）

和 OpenDuet 一樣分三段，介面也一樣（boot1 在 ESP 根目錄找 `boot`、讀到 20000h、DL = 開機磁碟），
所以和 OpenDuet 的各段可以互換，出問題時能一段一段對照。

```
BIOS INT 19h：第 0 磁區 → 0000:7C00，DL = 80h
 → boot0（MBR，440 bytes）：搬到 0600h；確認 INT 13h 延伸；讀 GPT 找 ESP（沒有 GPT：MBR 型別 0xEF，或 active）
                            → ESP 第一個磁區讀到 7C00h、檢查 55AA → 跳過去
 → boot1f32（ESP 開機磁區，512 bytes）：讀自己的 BPB → 根目錄找短檔名 BOOT → 沿 FAT 簇鏈讀到 2000:0000（上限約 448 KiB）
 → boot（第三段）：現在是測試程式 stage-test.bin；之後換成真正的 DUET
                   （16 位元：E820、VBE、A20、長模式 → 64 位元韌體核心：UEFI 表格、GOP、FAT32、PE 載入 → BOOTX64.EFI）
```

出錯時印 `boot0: X` 或 `boot1: X` 後停住：

| 訊息 | 意思 |
|---|---|
| boot0: E | BIOS 沒有 INT 13h 延伸讀取（LBA） |
| boot0: R／boot1: R | 讀磁碟失敗 |
| boot0: P | GPT 裡沒有 ESP（MBR 也沒有 0xEF 或 active 分割區） |
| boot0: S | ESP 的開機磁區沒有 55AA |
| boot1: N | ESP 根目錄沒有 BOOT |
| boot1: L | BOOT 太大（超過 20000h–8FFFFh） |

## 檔案

| 檔案 | 說明 |
|---|---|
| `boot0.asm` → `boot0.bin` | MBR 開機程式（變數放在 0500h，程式約 370 bytes） |
| `boot1f32.asm` → `boot1f32.bin` | FAT32 開機磁區（BPB 第 3–89 byte 是佔位，安裝時保留分割區自己的） |
| `stage-test.asm` → `stage-test.bin` | 第三段的測試程式：檢查自己後面 20 KiB 的圖樣，印 `Zeton DUET stage: drive 80, 20480 bytes OK`（螢幕＋COM1） |
| `build.sh` | 用 nasm 重新組譯（`.bin` 進 git，平常不需要 nasm） |

## 做映像、測試

```sh
node tools/mkdisk/mkdisk.mjs --esp os/build/x86_64/esp -o zeton-duet.img \
     --duet os/boot/duet --duet-boot os/boot/duet/stage-test.bin
cd emulator && node --test tests/zeton-duet.test.mjs
```

`emulator/tests/zeton-duet.test.mjs` 在模擬器的 PC 平台從 BIOS 開機，7 項：正常開機、簇不連續（FAT 鏈跳到後面）、
內容被改壞會報 BAD、只有 MBR 沒有 GPT、沒有 BOOT 檔、GPT 裡沒有 ESP、開機磁區沒有 55AA。

限制：只支援 512 bytes 磁區、需要 INT 13h 延伸讀取、GPT 分割區位置只看低 32 位元（2 TiB 以內）。

## 觀察開機階段（SCXML 狀態圖＋探針）

`zeton-duet.scxml`、`openduet.scxml` 是「預期的開機階段」狀態圖，模擬器的 `emulator/web/js/debug/stage-observer.js`
照圖在 PC 平台上下探針（`<zeton:probe pc=… | serial=… | screen=… event=…/>`，只在所屬狀態作用中時有效），
探針一觸發就送事件給狀態圖，所以看得出機器實際開到哪一段、卡在哪一段：

```
node emulator/tools/observe-boot.mjs build/zeton-duet.img os/boot/duet/zeton-duet.scxml
node emulator/tools/observe-boot.mjs build/zeton-duet.img os/boot/duet/openduet.scxml 60   # 真的 OpenDuet 映像
```

測試：`emulator/tests/zeton-duet-observe.test.mjs`（正常、boot0／boot1 錯誤碼、第三段壞掉、探針位址寫錯、openduet 圖的前三段）。
`openduet.scxml` 的位址照 OpenCore 原始碼與 README，還沒用真的 OpenDuet 映像驗證；不對時改圖就好。
