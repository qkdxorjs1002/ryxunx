/* SPDX-License-Identifier: GPL-2.0-only */
/* Runs with the foreign page tables, stack and descriptors. This can
 * read a single mapped data page. No indirect jump to staged data, no
 * host API calls, no Linux addresses in the request. See rx_mailbox. */
    movq 0x800(%rdi), %r8
    movq %cr3, %rax
    movq %rax, 32(%r8)
    movq 0(%r8), %rax
    movq 8(%r8), %rdx
    movl $512, %ecx
1:  rorq $3, %rax
    addq (%rdx), %rax
    addq $8, %rdx
    decl %ecx
    jnz 1b
    movq %rax, 16(%r8)
    movq 0(%r8), %rdx
    movq %rdx, 24(%r8)
    xorl %eax, %eax
