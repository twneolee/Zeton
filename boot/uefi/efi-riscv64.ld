/* Zeton UEFI Loader — riscv64 連結腳本
 * lld-link 不支援 RISC-V，所以先用 ld.lld 連結成 PIE ELF（BOOTRISCV64.elf），再由 tools/elf2efi 轉成 PE32+。
 * 規則（elf2efi 要求）：位址從 0x1000 開始（前 4 KiB 給 PE 標頭）、每個 PT_LOAD 對齊 4 KiB、只有 RELATIVE 重定位。 */
ENTRY(efi_main)

PHDRS
{
    text PT_LOAD FLAGS(5);      /* R-X */
    data PT_LOAD FLAGS(6);      /* RW- */
    dynamic PT_DYNAMIC FLAGS(6);
}

SECTIONS
{
    . = 0x1000;
    .text : { *(.text .text.*) } :text

    . = ALIGN(0x1000);
    .data : {
        *(.rodata .rodata.* .srodata .srodata.*)
        *(.data .data.* .sdata .sdata.*)
        *(.got .got.*)
        . = ALIGN(8);
        __start_zt_bindings = .;
        KEEP(*(zt_bindings))
        __stop_zt_bindings = .;
    } :data
    .dynamic : { *(.dynamic) } :data :dynamic
    .dynsym : { *(.dynsym) } :data
    .dynstr : { *(.dynstr) } :data
    .hash : { *(.hash) } :data
    .gnu.hash : { *(.gnu.hash) } :data
    .rela.dyn : { *(.rela.dyn) *(.rela.*) } :data
    .bss : { *(.sbss .sbss.*) *(.bss .bss.*) *(COMMON) } :data

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.riscv.attributes) *(.interp) }
}
