/* Zeton kernel — riscv64 linker script
 * 執行位址（VMA）三架構相同：0xFFFF_FFFF_8020_0000；載入位址（LMA）0x80200000，被占用時 loader 會放到別的 2 MiB 對齊位址。
 * ELF 進入點是實體位址（entry.S 開分頁前只用 PC 相對定址，所以放哪裡都能跑）。 */
KVMA = 0xFFFFFFFF80200000;
KLMA = 0x80200000;
_start_phys = _start - KVMA + KLMA;
ENTRY(_start_phys)

SECTIONS
{
    . = KVMA;
    __kernel_start = .;

    /* ---- 可執行、唯讀 ---- */
    .text : AT(ADDR(.text) - KVMA + KLMA) ALIGN(4K) { *(.text.entry) *(.text .text.*) }
    /* .zeton.text.<模組>.<state> 不在這裡列出：連結器把每個名稱各自輸出成 section（orphan），
       緊接在 .text 後面，讓 tools/statemap 讀得到每個 state 的範圍。 */

    /* ---- 唯讀 ---- */
    .rodata : AT(ADDR(.rodata) - KVMA + KLMA) ALIGN(4K) {
        __rodata_start = .;
        *(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN(8);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array))
        __init_array_end = .;
    }
    /* 名稱留著：tools/scxml-check 從 kernel.elf 讀這兩個 section，比對圖和動作 */
    zt_bindings : AT(ADDR(zt_bindings) - KVMA + KLMA) ALIGN(8) { __start_zt_bindings = .; KEEP(*(zt_bindings)) __stop_zt_bindings = .; }
    zt_charts : AT(ADDR(zt_charts) - KVMA + KLMA) ALIGN(8) { __start_zt_charts = .; KEEP(*(zt_charts)) __stop_zt_charts = .; }
    zt_objects : AT(ADDR(zt_objects) - KVMA + KLMA) ALIGN(8) { __start_zt_objects = .; KEEP(*(zt_objects)) __stop_zt_objects = .; }
    .zeton.scxml : AT(ADDR(.zeton.scxml) - KVMA + KLMA) { KEEP(*(.zeton.scxml)) BYTE(0) . = ALIGN(4K); __rodata_end = .; }

    /* ---- 可寫、不可執行（.zeton.data.*、.zeton.model.* 這些 orphan 也在這一段）---- */
    .data : AT(ADDR(.data) - KVMA + KLMA) ALIGN(4K) {
        *(.data .data.*)
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.*)
    }
    .bss : AT(ADDR(.bss) - KVMA + KLMA) ALIGN(4K) { __bss_start = .; *(.sbss .sbss.*) *(.bss .bss.*) *(COMMON) }

    __kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.riscv.attributes) }
}
