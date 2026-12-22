/* Zeton kernel — x86_64 linker script
 * 目前以實體位址 2 MiB 載入（UEFI identity map）。
 * 之後切換到 higher-half 時，把 VMA 改為 0xFFFFFFFF80200000 並用 AT() 指定 LMA。 */
ENTRY(_start)

SECTIONS
{
    . = 0x200000;
    __kernel_start = .;

    .text : ALIGN(4K) { *(.text.entry) *(.text .text.*) }
    /* .zeton.text.<模組>.<state> 不在這裡列出：連結器會把每個名稱各自輸出成 section
       （orphan），緊接在 .text 後面，讓 tools/statemap 讀得到每個 state 的範圍。 */

    .rodata : ALIGN(4K) { *(.rodata .rodata.*) . = ALIGN(4K); }
    /* .rodata 結尾對齊到頁：之後的 .zeton.model.* / .zeton.data.*（可寫）才不會和唯讀資料共用一頁 */
    .init_array : ALIGN(8) {
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array))
        __init_array_end = .;
    }
    .data : ALIGN(4K) { *(.data .data.*) }
    .bss : ALIGN(4K) { *(COMMON) *(.bss .bss.*) }

    __kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
