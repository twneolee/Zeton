.section .multiboot2, "a"
.align 8
mb2_header_start:
    .long 0xE85250D6                                        # Multiboot2 Magic
    .long 0                                                 # Architecture: i386/x86
    .long mb2_header_end - mb2_header_start                 # Header 總長度
    .long -(0xE85250D6 + 0 + (mb2_header_end - mb2_header_start))

    # --- 👇 新增：Framebuffer 圖形模式請求 Tag (Type = 5, Size = 20) ---
    .align 8
    .word 5                         # Type: MULTIBOOT_HEADER_TAG_FRAMEBUFFER
    .word 0                         # Flags: 0 (必要標籤)
    .long 20                        # Size: 20 bytes
    .long 1024                      # Width: 1024 像素
    .long 768                       # Height: 768 像素
    .long 32                        # Depth: 32 bpp (BGRA8888)

    # --- End Tag (Type = 0, Size = 8) ---
    .align 8
    .word 0
    .word 0
    .long 8
mb2_header_end:
