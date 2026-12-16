/* SPDX-License-Identifier: APSL-2.0 */
ENTRY(_start)
SECTIONS {
    . = 0x20000000;
    .multiboot : { KEEP(*(.multiboot)) }
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    . = ALIGN(4096);
    .data : { *(.data*) }
    .bss : { *(.bss*) }
}
