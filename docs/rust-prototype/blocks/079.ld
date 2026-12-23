OUTPUT_FORMAT(elf64-x86-64)
ENTRY(bios_kernel_entry)

SECTIONS
{
    /* Legacy BIOS Stage 1 會將核心從磁碟讀入實體位址 0x10000 */
    . = 0x10000;

    .text : ALIGN(16) {
        *(.text.bios_entry)
        *(.text .text.*)
    }

    .rodata : ALIGN(4K) {
        *(.rodata .rodata.*)
    }

    .data : ALIGN(4K) {
        *(.data .data.*)
    }

    .bss : ALIGN(4K) {
        sbss = .;
        *(COMMON)
        *(.bss .bss.*)
        ebss = .;
    }
}
