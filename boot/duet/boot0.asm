; Zeton DUET — boot0：MBR 開機程式（磁碟第 0 磁區的前 440 bytes）
;
; BIOS 把第 0 磁區讀到 0000:7C00、DL = 開機磁碟，跳過來。boot0：
;   1. 把自己搬到 0000:0600（騰出 7C00h 給下一段）
;   2. 確認 BIOS 有 INT 13h 延伸讀取（LBA，AH=41h／42h）
;   3. 讀 LBA 1：是 GPT（"EFI PART"）就在分割表找 ESP（型別 GUID C12A7328-…）；
;      不是 GPT 就看 MBR 分割表：先找型別 0xEF，再找 active（0x80）的分割區
;   4. 把那個分割區的第一個磁區（boot1f32）讀到 0000:7C00、檢查 55AA，跳過去：DL = 開機磁碟
;      （MBR 時 DS:SI 指向那筆分割表項目，和傳統 MBR 一樣）
; 出錯：印 "boot0: X" 後停住。X：E 沒有 LBA 延伸、R 讀取失敗、P 找不到分割區、S 開機磁區沒有 55AA
;
; 組譯：nasm -f bin -o boot0.bin boot0.asm（440 bytes；磁碟簽章與分割表由 mkdisk 保留）
        bits 16
        org 0x0600

BUF     equ 0x8000                      ; 讀磁區用的暫存區
GPTHDR  equ BUF

start:
        cli
        xor ax, ax
        mov ss, ax
        mov sp, 0x7C00
        mov ds, ax
        mov es, ax
        cld
        mov si, 0x7C00
        mov di, 0x0600
        mov cx, 256
        rep movsw
        jmp 0:relocated
relocated:
        sti
        mov [drive], dl
        mov word [entry], 0

        mov ah, 0x41                    ; INT 13h 延伸？
        mov bx, 0x55AA
        int 0x13
        mov al, 'E'
        jc fail
        cmp bx, 0xAA55
        jne fail
        test cl, 1
        jz fail

        xor eax, eax                    ; LBA 1 → BUF
        inc ax
        call read1
        cmp dword [GPTHDR], 'EFI '
        jne mbr
        cmp dword [GPTHDR + 4], 'PART'
        jne mbr

; ---- GPT ----
        mov eax, [GPTHDR + 72]          ; 分割表起始 LBA（低 32 位元）
        mov [elba], eax
        mov ecx, [GPTHDR + 80]          ; 項目數
        mov ebx, [GPTHDR + 84]          ; 每筆大小
        xor edi, edi                    ; 目前讀到的分割表位移（bytes）
        or dword [cached], -1
.next:
        test ecx, ecx
        jz nopart
        mov eax, edi
        shr eax, 9                      ; 第幾個磁區
        cmp eax, [cached]
        je .have
        mov [cached], eax
        add eax, [elba]
        call read1
.have:
        mov si, di
        and si, 511
        add si, BUF
        push di
        push cx
        mov di, espguid
        mov cx, 8
        repe cmpsw
        pop cx
        pop di
        je .found
        add edi, ebx
        dec ecx
        jmp .next
.found:
        mov si, di
        and si, 511
        mov eax, [BUF + si + 32]        ; 起始 LBA（低 32 位元）
        jmp boot_part

; ---- MBR ----
mbr:
        mov si, 0x07BE                  ; 搬過來之後的分割表
        mov cx, 4
.type:  cmp byte [si + 4], 0xEF
        je .use
        add si, 16
        loop .type
        mov si, 0x07BE
        mov cx, 4
.act:   cmp byte [si], 0x80
        je .use
        add si, 16
        loop .act
        jmp nopart
.use:   mov [entry], si
        mov eax, [si + 8]

; ---- 讀分割區第一個磁區到 7C00h、跳過去 ----
boot_part:
        mov word [dap + 4], 0x7C00
        call read1
        mov al, 'S'
        cmp word [0x7DFE], 0xAA55
        jne fail
        mov dl, [drive]
        mov si, [entry]
        jmp 0:0x7C00

nopart: mov al, 'P'
fail:   mov si, msg
        mov [msgch], al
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

; 讀一個磁區：EAX = LBA（低 32 位元），目的地 = [dap+4]（預設 BUF）
read1:
        mov [dap + 8], eax
        mov si, dap
        mov ah, 0x42
        mov dl, [drive]
        int 0x13
        mov al, 'R'
        jc fail
        mov word [dap + 4], BUF         ; 下一次回到暫存區
        ret

dap:    db 16, 0
        dw 1                            ; 磁區數
        dw BUF, 0                       ; 位移、區段
        dq 0                            ; LBA
espguid: db 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B
msg:    db "boot0: "
msgch:  db "?", 13, 10, 0

drive   equ 0x0500                      ; 變數放在 0500h（不佔開機程式空間）
elba    equ 0x0504
cached  equ 0x0508
entry   equ 0x050C

        times 440 - ($ - $$) db 0
