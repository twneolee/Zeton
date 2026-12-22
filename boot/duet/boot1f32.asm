; Zeton DUET — boot1f32：FAT32 分割區（ESP）的開機磁區
;
; boot0 把它讀到 0000:7C00、DL = 開機磁碟，跳過來。它：
;   1. 讀自己的 BPB（第 3–89 byte，mkdisk 安裝時保留分割區原本的）算出 FAT 與資料區位置
;   2. 走根目錄的簇鏈，找短檔名 "BOOT"（不是目錄）
;   3. 沿著 FAT 簇鏈把整個檔案讀到 2000:0000（20000h，最多到 9000:0000 之前，約 448 KiB）
;   4. 跳到 2000:0000：DL = 開機磁碟（和 OpenDuet 的 boot 檔同一個進入方式）
; 出錯：印 "boot1: X" 後停住。X：R 讀取失敗、N 找不到 BOOT、L 檔案太大
; 只支援 512 bytes 磁區；需要 INT 13h 延伸讀取（boot0 已經確認過）。
;
; 組譯：nasm -f bin -o boot1f32.bin boot1f32.asm（512 bytes）
        bits 16
        org 0x7C00

BUF     equ 0x8000                      ; 目錄磁區
FATBUF  equ 0x8200                      ; FAT 磁區
LOADSEG equ 0x2000
MAXSEG  equ 0x9000

        jmp short start
        nop
        times 90 - ($ - $$) db 0        ; BPB（安裝時換成分割區自己的）

bpb_spc     equ 0x7C00 + 13
bpb_rsvd    equ 0x7C00 + 14
bpb_nfats   equ 0x7C00 + 16
bpb_hidden  equ 0x7C00 + 28
bpb_fatsz   equ 0x7C00 + 36
bpb_rootcl  equ 0x7C00 + 44

; 變數（7C00h 以下、堆疊以上沒用到的地方）
drive   equ 0x0500
fatlba  equ 0x0504                      ; FAT 起點（絕對 LBA）
datalba equ 0x0508                      ; 資料區起點（絕對 LBA）
fatcache equ 0x050C                     ; FATBUF 裡是哪個 FAT 磁區

start:
        cli
        xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 0x7C00
        sti
        cld
        mov [drive], dl
        or dword [fatcache], -1

        movzx eax, word [bpb_rsvd]
        add eax, [bpb_hidden]
        mov [fatlba], eax
        movzx ecx, byte [bpb_nfats]
        mov edx, [bpb_fatsz]
.f:     add eax, edx
        loop .f
        mov [datalba], eax

; ---- 在根目錄找 BOOT ----
        mov eax, [bpb_rootcl]
.dircl: call clus2lba                   ; EAX = 簇的第一個磁區，CX = 每簇磁區數
.dirsec:
        push eax
        push cx
        mov bx, BUF
        xor dx, dx
        call read1
        mov si, BUF
.ent:   cmp byte [si], 0                ; 目錄結束
        je notfound
        test byte [si + 11], 0x18       ; 目錄、磁碟標籤（含 LFN 項目）不算
        jnz .skip
        push si
        mov di, name
        mov cx, 11
        repe cmpsb
        pop si
        je found
.skip:  add si, 32
        cmp si, BUF + 512
        jb .ent
        pop cx
        pop eax
        inc eax
        loop .dirsec
        call nextclus                   ; EAX 已經是下一個磁區；要的是目前的簇 → 由 curclus 記
        jc notfound
        jmp .dircl

found:
        pop cx
        pop eax
        mov ax, [si + 20]               ; 檔案的第一個簇
        shl eax, 16
        mov ax, [si + 26]
        mov [curclus], eax
        mov dx, LOADSEG                 ; 目的地區段
.filecl:
        mov eax, [curclus]
        call clus2lba
.filesec:
        cmp dx, MAXSEG
        mov bl, 'L'
        jae failbl
        xor bx, bx
        push eax
        call read1                      ; DX:BX
        pop eax
        add dx, 512 / 16
        inc eax
        loop .filesec
        call nextclus
        jnc .filecl
        mov dl, [drive]
        jmp LOADSEG:0

; EAX = 簇號 → EAX = 第一個磁區的 LBA，CX = 每簇磁區數；同時記住目前的簇
clus2lba:
        mov [curclus], eax
        sub eax, 2
        movzx ecx, byte [bpb_spc]
        push edx
        mul ecx
        pop edx
        add eax, [datalba]
        ret

; 目前的簇（curclus）→ 下一個簇（存回 curclus、也放在 EAX）；鏈結束時 CF = 1
nextclus:
        push dx
        mov eax, [curclus]
        shl eax, 2                      ; ×4 bytes
        movzx ebx, ax
        and bx, 511                     ; 在磁區內的位移
        shr eax, 9
        add eax, [fatlba]
        cmp eax, [fatcache]
        je .have
        mov [fatcache], eax
        push bx
        mov bx, FATBUF
        xor dx, dx
        call read1
        pop bx
.have:  mov eax, [FATBUF + bx]
        and eax, 0x0FFFFFFF
        pop dx
        cmp eax, 0x0FFFFFF8
        cmc                             ; ≥ 結束標記 → CF = 1
        jc .r
        cmp eax, 2
        jb .bad
        mov [curclus], eax
        clc
.r:     ret
.bad:   stc
        ret

; 讀一個磁區：EAX = LBA，DX:BX = 目的地
read1:
        pushad
        mov [dap + 8], eax
        mov [dap + 4], bx
        mov [dap + 6], dx
        mov si, dap
        mov ah, 0x42
        mov dl, [drive]
        int 0x13
        popad
        mov bl, 'R'
        jc failbl
        ret

notfound:
        mov bl, 'N'
failbl: mov [msgch], bl
        mov si, msg
.p:     lodsb
        test al, al
        jz .h
        mov ah, 0x0E
        mov bx, 7
        int 0x10
        jmp .p
.h:     cli
        hlt
        jmp .h

dap:    db 16, 0
        dw 1
        dw 0, 0
        dq 0
name:   db "BOOT       "
msg:    db "boot1: "
msgch:  db "?", 13, 10, 0
curclus equ 0x0510

        times 510 - ($ - $$) db 0
        dw 0xAA55
