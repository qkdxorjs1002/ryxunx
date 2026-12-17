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
    ASSERT(SIZEOF(.text) <= 12160, "XNU early platform text too large")
    . = 0xffffff8100102f80;
    .thread : { KEEP(*(.thread)) } :text
    ASSERT(SIZEOF(.thread) <= 128, "thread entry overlaps host call gate")
    . = 0xffffff8100103000;
    .hostcall : { KEEP(*(.hostcall)) *(.hostcall.*) } :text
    ASSERT(SIZEOF(.hostcall) <= 4096, "I/O entry crosses executable page")
    . = 0xffffff8100104000;
    .rodata : { *(.rodata .rodata.*) } :constants
    ASSERT(SIZEOF(.rodata) <= 4096, "XNU early platform constants too large")
    . = 0xffffff8100105000;
    .data : {
        BYTE(0)
        *(.data .data.*)
        *(.bss .bss.* COMMON)
    } :data
    /* The last page is reserved for the linked boot_args page. */
    ASSERT(SIZEOF(.data) <= 4096, "XNU early platform data too large")
    /DISCARD/ : { *(.comment .note* .eh_frame*) }
}
