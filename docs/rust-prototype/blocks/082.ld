OUTPUT_ARCH(aarch64)
ENTRY(_start)

BASE_ADDRESS = 0x40080000;

SECTIONS
{
    . = BASE_ADDRESS;

    .text : ALIGN(4K) {
        KEEP(*(.text.boot))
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

    . = ALIGN(4K);
    ekernel = .;
}
