/* SPDX-License-Identifier: APSL-2.0 */
ENTRY(rx_platform_start)
PHDRS {
    text PT_LOAD FLAGS(5);
    constants PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    . = 0xffffff8100100000;
    .text : {
        KEEP(*(.text.entry))
        *(.text .text.*)
    } :text
    ASSERT(SIZEOF(.text) <= 4096, "XNU early platform text too large")
    . = 0xffffff8100101000;
    .rodata : { *(.rodata .rodata.*) } :constants
    ASSERT(SIZEOF(.rodata) <= 4096, "XNU early platform constants too large")
    . = 0xffffff8100102000;
    .data : {
        BYTE(0)
        *(.data .data.*)
        *(.bss .bss.* COMMON)
    } :data
    ASSERT(SIZEOF(.data) <= 4096, "XNU early platform data too large")
    /DISCARD/ : { *(.comment .note* .eh_frame*) }
}
