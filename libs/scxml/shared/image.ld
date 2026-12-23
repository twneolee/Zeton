/* 共用的直譯器映像：固定位址、整塊唯讀可執行，開頭是 Api 表。不能有任何可寫的資料——那會變成大家共用的狀態 */
SECTIONS
{
    . = 0x3F00000000;
    .image : { *(.scxml_api) *(.text .text.*) *(.rodata .rodata.* .srodata .srodata.*) }
    .writable : { *(.data .data.*) *(.sdata .sdata.*) *(.sbss .sbss.*) *(.bss .bss.*) *(COMMON) *(.init_array*) *(.got .got.*) }
    ASSERT(SIZEOF(.writable) == 0, "libscxml.img: the shared interpreter must not have writable data")
    ASSERT(SIZEOF(.image) <= 0x200000, "libscxml.img: too big")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.riscv.attributes) }
}
