/* SPDX-License-Identifier: APSL-2.0 */
.section .multiboot,"a"
.align 4
.long 0x1badb002, 3, -(0x1badb002 + 3)
.section .bss,"aw",@nobits
.align 16
.skip 32768
stack_end:
.text
.globl _start
_start:
    cli
    cld
    mov $stack_end,%esp
    sub $8,%esp
    push %ebx
    push %eax
    call boot
.section .note.GNU-stack,"",@progbits
