.code16
.section .text
.globl _bios_start

_bios_start:
    # 1. 初始化 16-bit 區段暫存器與堆疊
    cli
    xor %ax, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x7C00, %sp                # 堆疊往下長，避開 0x7C00 程式碼區
    sti

    mov %dl, (boot_drive)           # 保存 BIOS 傳入的開機磁碟代號 (例如 0x80 = 第一顆硬碟)

    # 2. 透過 BIOS INT 0x13 (AH=0x42 LBA 擴充讀取) 將後續磁區讀入記憶體 0x10000 (ES=0x1000, BX=0x0000)
    mov $dap_packet, %si
    mov $0x42, %ah
    mov (boot_drive), %dl
    int $0x13
    jc disk_error

    # 3. 透過 BIOS VBE (INT 0x10, AX=0x4F02) 切換螢幕至 1024x768x32 圖形模式 (Mode 0x118 + Linear FB 0x4000)
    mov $0x4F02, %ax
    mov $0x4118, %bx                # 0x118 (1024x768x32) | 0x4000 (啟用線性顯存 LFB)
    int $0x10

    # 4. 取得 VBE 模式資訊 (包含 Framebuffer 實體基底位址) 存入 0x0500 供後續 64-bit 核心讀取
    mov $0x4F01, %ax
    mov $0x0118, %cx
    xor %di, %di
    mov $0x0050, %bx
    mov %bx, %es                    # ES:DI = 0x0050:0x0000 = 實體位址 0x0500
    int $0x10

    # 5. 開啟 Fast A20 Gate (允許存取 1MB 以上實體記憶體)
    in $0x92, %al
    or $0x02, %al
    out %al, $0x92

    # 6. 載入 32-bit GDT 並切換進入 32-bit 保護模式 (Protected Mode)
    cli
    lgdt gdt32_ptr
    mov %cr0, %eax
    or $0x01, %eax                  # 設定 CR0.PE = 1
    mov %eax, %cr0
    ljmp $0x08, $protected_mode_32  # 遠跳轉清空指令管線，正式進入 32-bit 模式！

disk_error:
    hlt
    jmp disk_error

# --- 32-bit 保護模式跳板：接著直接跳入我們之前寫好的 64-bit Long Mode 設定 ---
.code32
protected_mode_32:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x90000, %esp

    # 跳轉至剛剛從硬碟讀入 0x10000 的 ZeroN 64-bit 核心入口！
    jmp $0x08, $0x10000

# --- 資料區 ---
boot_drive: .byte 0

# Disk Address Packet (DAP)：告訴 BIOS 從 LBA 第 1 磁區開始讀取 128 個磁區 (64KB) 到 0x1000:0x0000
.align 4
dap_packet:
    .byte 0x10                      # Packet 大小 = 16 Bytes
    .byte 0                         # 保留
    .word 128                       # 要讀取的磁區數量 (128 * 512B = 64KB，可依核心大小調高)
    .word 0x0000                    # 目標偏移量 Offset
    .word 0x1000                    # 目標區段 Segment (0x1000 << 4 = 0x10000)
    .quad 1                         # 起始 LBA 磁區編號 (Sector 1，緊接在 MBR Sector 0 之後)

.align 8
gdt32:
    .quad 0x0000000000000000        # Null
    .quad 0x00CF9A000000FFFF        # 0x08: 32-bit Code (Base=0, Limit=4GB)
    .quad 0x00CF92000000FFFF        # 0x10: 32-bit Data (Base=0, Limit=4GB)
gdt32_ptr:
    .word . - gdt32 - 1
    .quad gdt32

# 填充至第 510 位元組，並寫入傳統 BIOS 開機魔術數字 0x55AA
.org 510
.word 0xAA55
