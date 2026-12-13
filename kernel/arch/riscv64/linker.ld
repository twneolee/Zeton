/* NovaOS kernel — riscv64 linker script
 * 載入位址 0x8020_0000：RAM 起點 0x8000_0000 前 2 MiB 留給韌體（OpenSBI），與 QEMU virt 慣例相同。 */
ENTRY(_start)

SECTIONS
{
    . = 0x80200000;
    __kernel_start = .;

    .text : ALIGN(4K) { *(.text.entry) *(.text .text.*) }
    /* .wuji.text.<模組>.<state> 不在這裡列出：連結器各自輸出成 section（orphan），保留每個 state 的範圍 */

    .rodata : ALIGN(4K) { *(.rodata .rodata.* .srodata .srodata.*) . = ALIGN(4K); }
    .init_array : ALIGN(8) {
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array))
        __init_array_end = .;
    }
    .data : ALIGN(4K) {
        *(.data .data.*)
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.*)
    }
    .bss : ALIGN(4K) { *(.sbss .sbss.*) *(COMMON) *(.bss .bss.*) }

    __kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.riscv.attributes) }
}
