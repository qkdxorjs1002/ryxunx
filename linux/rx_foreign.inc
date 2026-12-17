/* SPDX-License-Identifier: GPL-2.0-only */
/* Runs with the foreign page tables, stack and descriptors. This can
 * read a single mapped data page. No indirect jump to staged data, no
 * host API calls, no Linux addresses in the request. See rx_mailbox. */
#include "fki_boot.h"
#include "rx_io.h"
#include "rx_linked.h"
#if RX_HAS_LOCAL
    /* A deliberate exception in the disposable VM. The common trap
     * handler must restore Linux's original GS as well as its CR3. */
    cmpq $3, 0x58(%rdi)
    jne .Lrx_no_test_fault
    leaq .Lrx_gs_expected_fault(%rip), %rax
    movq %rax, 0xf8(%rdi)
#if RX_HAS_THREADS
    /* Exercise recovery from outside the control region before beginning
     * the first worker on this CPU. No live stack is being displaced. */
    movabsq $(RX_THREAD_BASE + RX_THREAD_BYTES - RX_THREAD_RESERVE), %rsp
#endif
.Lrx_gs_expected_fault:
    ud2
.Lrx_no_test_fault:
    cmpq $4, 0x58(%rdi)
    jne .Lrx_no_test_nmi
    /* Report readiness only in the complete foreign context. The
     * Linux handler checks its own GS and acknowledges the interrupt.
     * Bound the wait by a TSC deadline, even if the other CPU stalls. */
    rdgsbase %r10
    cmpq 0xf0(%rdi), %r10
    jne .Lrx_probe_failed
    rdtsc
    shlq $32, %rdx
    orq %rdx, %rax
    movq %rax, %r11
    movq $1, 0x100(%rdi)
.Lrx_probe_wait:
    pause
    cmpq $0, 0x108(%rdi)
    jne .Lrx_probe_after
    rdtsc
    shlq $32, %rdx
    orq %rdx, %rax
    subq %r11, %rax
    cmpq 0xc0(%rdi), %rax
    jb .Lrx_probe_wait
    jmp .Lrx_probe_failed
.Lrx_probe_after:
    cmpq $1, 0x108(%rdi)
    jne .Lrx_probe_failed
    rdgsbase %rax
    cmpq %r10, %rax
    jne .Lrx_probe_failed
    movq %cr3, %rax
    cmpq 0x10(%rdi), %rax
    jne .Lrx_probe_failed
    xorl %eax, %eax
    jmp .Lrx_probe_exit
.Lrx_probe_failed:
    movl $103, %eax
.Lrx_probe_exit:
    movq $0, 0x100(%rdi)
    jmp .Lrx_done
.Lrx_no_test_nmi:
#endif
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
