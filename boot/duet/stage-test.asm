; Zeton DUET — 測試用的 boot 檔（之後換成真正的 DUET 第三段）
;
; boot1f32 把它讀到 2000:0000、DL = 開機磁碟。它檢查自己後面約 20 KiB 的固定圖樣都正確
; （等於驗證 boot1f32 沿著 FAT 簇鏈把多個簇都讀對了），把結果印在螢幕（INT 10h）和 COM1，然後停住：
;   "Zeton DUET stage: drive 80, 20480 bytes OK"   或   "... BAD"
        bits 16
        org 0

PATLEN  equ 20480

start:
        mov ax, cs
        mov ds, ax
        mov [drive], dl
        cld
        ; 圖樣：第 i 個 byte = (i × 7 + 3) & 0xFF
        mov si, pattern
        xor cx, cx                      ; i
        mov byte [okflag], 1
.chk:   mov al, cl
        mov bl, 7
        mul bl
        add al, 3
        cmp al, [si]
        je .n
        mov byte [okflag], 0
.n:     inc si
        inc cx
        cmp cx, PATLEN
        jb .chk

        mov si, m1
        call puts
        mov al, [drive]
        call puthex
        mov si, m2
        call puts
        mov si, mok
        cmp byte [okflag], 1
        je .p
        mov si, mbad
.p:     call puts
.h:     cli
        hlt
        jmp .h

puts:   lodsb
        test al, al
        jz .r
        call putc
        jmp puts
.r:     ret

puthex: push ax
        shr al, 4
        call .d
        pop ax
        and al, 15
.d:     add al, '0'
        cmp al, '9'
        jbe putc
        add al, 7
putc:   push ax
        mov ah, 0x0E
        mov bx, 7
        int 0x10
        mov dx, 0x3FD                   ; COM1：等 THR 空了再送
.w:     in al, dx
        test al, 0x20
        jz .w
        pop ax
        mov dx, 0x3F8
        out dx, al
        ret

m1:     db "Zeton DUET stage: drive ", 0
m2:     db ", 20480 bytes ", 0
mok:    db "OK", 13, 10, 0
mbad:   db "BAD", 13, 10, 0
drive:  db 0
okflag: db 0

        align 16
pattern:
%assign i 0
%rep PATLEN
        db (i * 7 + 3) & 0xFF
%assign i i+1
%endrep
