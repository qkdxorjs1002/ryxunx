/* SPDX-License-Identifier: GPL-2.0-only */
/* Runs with the foreign page tables, stack and descriptors. This can
 * read a single mapped data page. No indirect jump to staged data, no
 * host API calls, no Linux addresses in the request. See rx_mailbox. */
#include "fki_boot.h"
#include "rx_io.h"
    movq 0x800(%rdi), %r8
    movq %cr3, %rax
    movq %rax, 32(%r8)
    cmpq $1, 0x58(%rdi)
    jne .Lrx_page
    /* Fixed guest address, backed only by this build's measured PE image. */
    leaq RX_BOOT_SLOT(%r8), %rdi
    leaq RX_IO_PAGE(%r8), %rsi
    movabsq $RX_PLATFORM, %rax
    CALL_NOSPEC rax
    jmp .Lrx_done
.Lrx_page:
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
.Lrx_done:
