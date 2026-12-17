/* SPDX-License-Identifier: APSL-2.0 */
/*
 * Cooperative SysV AMD64 call stack, private to the PE. The assembly never
 * crosses into Linux. Both contexts run under the same foreign CR3. Only
 * the outer XNU entry returns to the world switch. Its next entry resumes
 * the call after Linux has completed the request on its own stack.
 *
 * M0's primary stack is 16 KiB. Use the upper page for entry and reserve
 * the lower part for calls that can yield. Staying within the same M0
 * region preserves the exception and NMI lookup by stack address.
 */
.text
.macro save
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
.endm
.macro restore
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret
.endm
.globl rx_coop_step
.type rx_coop_step,@function
rx_coop_step:
    endbr64
    save
    movq %rsp,0(%rdi)
    cmpq $0,8(%rdi)
    jne .Lresume
    movq %rdi,%r12
    subq $4096,%rsp
    andq $-16,%rsp
    call rx_disk_job
    movq 0(%r12),%rsp
    movq $0,0(%r12)
    restore
.Lresume:
    movq 8(%rdi),%rsp
    movq $0,8(%rdi)
    restore
.size rx_coop_step,.-rx_coop_step

.globl rx_coop_yield
.type rx_coop_yield,@function
rx_coop_yield:
    endbr64
    save
    movq %rsp,8(%rdi)
    movq 0(%rdi),%rsp
    movq $0,0(%rdi)
    xorl %eax,%eax
    restore
.size rx_coop_yield,.-rx_coop_yield
.section .note.GNU-stack,"",@progbits
