/* SPDX-License-Identifier: APSL-2.0 */
/* QEMU only. XNU's _pstart uses a flat, unpaged 32-bit environment. */
.text
.globl enter_legacy
.type enter_legacy,@function
enter_legacy:
    cli
    cld
    leaq gdt(%rip), %rax
    movq %rax, gdtr+2(%rip)
    lgdt gdtr(%rip)
    pushq $8
    leaq compat(%rip), %rax
    pushq %rax
    lretq
.code32
compat:
    movl $16, %eax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs
    movl %cr0, %eax
    andl $0x7fffffff, %eax
    movl %eax, %cr0
    movl $0xc0000080, %ecx
    rdmsr
    andl $0xfffffeff, %eax
    wrmsr
    /* No further firmware access. See struct transfer in efi.c. */
    movl %edi, %ebp
    movl 0(%ebp), %eax
    movl 4(%ebp), %edx
    movl 8(%ebp), %esi
    movl 12(%ebp), %edi
    movl 16(%ebp), %ecx
    rep movsl
    jmp *%edx
.size enter_legacy, .-enter_legacy
.data
.align 8
gdt:
    .quad 0
    .quad 0x00cf9a000000ffff
    .quad 0x00cf92000000ffff
gdtr:
    .word gdtr-gdt-1
    .quad 0
.section .note.GNU-stack,"",@progbits
