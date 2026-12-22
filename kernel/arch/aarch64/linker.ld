/* Zeton kernel — aarch64 linker script
 * 載入位址 0x4020_0000：RAM 起點 0x4000_0000（QEMU virt）後 2 MiB，前面留給韌體／DTB。 */
ENTRY(_start)

SECTIONS
{
    . = 0x40200000;
    __kernel_start = .;

    .text : ALIGN(4K) { *(.text.entry) *(.text .text.*) }
    /* .zeton.text.<模組>.<state> 不在這裡列出：連結器各自輸出成 section（orphan），保留每個 state 的範圍 */

    .rodata : ALIGN(4K) { *(.rodata .rodata.*) . = ALIGN(4K); }
    .init_array : ALIGN(8) {
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array))
        __init_array_end = .;
    }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { *(.bss .bss.*) *(COMMON) }

    __kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
