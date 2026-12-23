/* Zeton 使用者程式：靜態連結、段落頁對齊、不會同時可寫又可執行（核心的載入器只收這種） */
ENTRY(_start)
PHDRS { text PT_LOAD FLAGS(5); rodata PT_LOAD FLAGS(4); data PT_LOAD FLAGS(6); }
SECTIONS
{
    . = 0x400000;
    .text : ALIGN(4K) { *(.text.start) *(.text .text.*) } :text
    .rodata : ALIGN(4K) { *(.rodata .rodata.*) *(.srodata .srodata.*) } :rodata
    .data : ALIGN(4K) { *(.data .data.*) __global_pointer$ = . + 0x800; *(.sdata .sdata.*) } :data
    .bss : { *(.sbss .sbss.*) *(.bss .bss.*) *(COMMON) } :data
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.riscv.attributes) }
}
