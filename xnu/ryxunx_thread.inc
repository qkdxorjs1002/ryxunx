/* SPDX-License-Identifier: APSL-2.0 */
/* Included by osfmk/i386/pcb.c in the x86 DEVELOPMENT kernel. The early
 * platform serializes service jobs. A worker is a kernel-only context;
 * there is no user PCB, task pmap, FP owner, run queue or BSD identity.
 * Switch_context and Thread_continue are XNU's own x86_64 assembly.
 * This code is not entered by normal, standalone XNU startup. */
#if DEVELOPMENT && defined(__x86_64__)
#include "rx_thread.h"
_Static_assert(KERNEL_STACK_SIZE==RX_THREAD_BYTES, "XNU stack layout");
_Static_assert(sizeof(struct thread_kernel_state)<=RX_THREAD_RESERVE &&
               sizeof(struct thread_kernel_state)%16==0, "x86 kernel state layout");
_Static_assert(offsetof(struct thread_kernel_state,machine)==0, "IKS placement");

static struct {
    struct thread caller;
    struct thread worker;
    struct rx_thread_stats totals;
    uintptr_t guard;
    int status;
    bool suspended;
    bool in_worker;
} rx_boot_pair;

/* Only before the private late-constant page is locked by the platform. */
__attribute__((used,noinline)) static int
rx_fki_stack_init(void)
{
    if (kernel_stack_size || rx_boot_pair.totals.version) return -1;
    kernel_stack_size=KERNEL_STACK_SIZE;
    rx_boot_pair.totals.version=RX_THREAD_VERSION;
    rx_boot_pair.totals.saved_bytes=sizeof(struct thread_kernel_state);
    rx_boot_pair.totals.stack_bytes=KERNEL_STACK_SIZE;
    return 0;
}

static inline uintptr_t
rx_live_sp(void)
{
    uintptr_t sp;
    __asm__ volatile("movq %%rsp, %0" : "=r"(sp));
    return sp;
}

static bool
rx_on_context(thread_t t)
{
    cpu_data_t *cdp=current_cpu_datap();
    uintptr_t sp=rx_live_sp();
    return current_thread()==t && cdp->cpu_active_thread==t &&
           cdp->cpu_active_stack==t->kernel_stack &&
           cdp->cpu_kernel_stack==(uintptr_t)STACK_IKS(t->kernel_stack) &&
           sp>=t->kernel_stack+1024 && sp<cdp->cpu_kernel_stack &&
           (unsigned int)cpu_number()==rx_boot_pair.totals.cpu &&
           !ml_get_interrupts_enabled();
}

/* Called from the PE's synchronous host call gate. A complete switch
 * back to the bootstrap stack precedes every Linux operation. */
__attribute__((used,noinline)) static int
rx_fki_thread_yield(void)
{
    volatile uintptr_t token=rx_boot_pair.guard;
    if (!rx_boot_pair.in_worker || rx_boot_pair.suspended ||
        !rx_on_context(&rx_boot_pair.worker)) return -1;
    rx_boot_pair.suspended=true;
    rx_boot_pair.in_worker=false;
    rx_boot_pair.totals.yields++;
    rx_boot_pair.totals.switches++;
    thread_t previous=Switch_context(&rx_boot_pair.worker,NULL,&rx_boot_pair.caller);
    return previous==&rx_boot_pair.caller && rx_boot_pair.in_worker && !rx_boot_pair.suspended &&
           token==rx_boot_pair.guard && rx_on_context(&rx_boot_pair.worker) ? 0 : -2;
}

__attribute__((noreturn,noinline)) static void
rx_fki_worker(thread_t previous)
{
    int rc=-1;
    if (previous==&rx_boot_pair.caller && rx_boot_pair.in_worker &&
        rx_on_context(&rx_boot_pair.worker)) {
        int (*entry)(void)=(int (*)(void))(uintptr_t)RX_THREAD_ENTRY;
        rc=entry();
        if (!rx_on_context(&rx_boot_pair.worker)) rc=-2;
    }
    rx_boot_pair.status=rc;
    rx_boot_pair.in_worker=false;
    rx_boot_pair.totals.finishes++;
    rx_boot_pair.totals.switches++;
    (void)Switch_context(&rx_boot_pair.worker,NULL,&rx_boot_pair.caller);
    __builtin_trap(); /* A finished worker must be started on a new stack. */
}

__attribute__((used,noinline)) static int
rx_fki_thread_step(unsigned int resume, struct rx_thread_stats *out)
{
    cpu_data_t *cdp=current_cpu_datap();
    thread_t host=&rx_boot_pair.caller, worker=&rx_boot_pair.worker;
    unsigned int cpu=(unsigned int)cpu_number();
    uintptr_t sp=rx_live_sp();
    uintptr_t end=(sp & ~(uintptr_t)RX_THREAD_HOST_MASK)+RX_THREAD_HOST_END;
    uintptr_t *guard=(uintptr_t *)(uintptr_t)RX_THREAD_BASE;
    if (!out || resume>1 || rx_boot_pair.in_worker || resume!=rx_boot_pair.suspended ||
        kernel_stack_size!=RX_THREAD_BYTES || rx_boot_pair.totals.version!=RX_THREAD_VERSION ||
        cdp->cpu_active_thread || cdp->cpu_active_stack || cdp->cpu_kernel_stack ||
        sp>=end-RX_THREAD_RESERVE || sp<end-RX_THREAD_BYTES+1024 ||
        ml_get_interrupts_enabled()) return -3;
    if (!resume) {
        worker->kernel_stack=RX_THREAD_BASE;
        thread_initialize_kernel_state(worker);
        struct x86_kernel_state *ks=STACK_IKS(worker->kernel_stack);
        *ks=(struct x86_kernel_state){0};
        ks->k_rbp=0;
        ks->k_rip=(uintptr_t)Thread_continue;
        ks->k_rbx=(uintptr_t)rx_fki_worker;
        ks->k_rsp=(uintptr_t)ks;
        rx_boot_pair.totals.cpu=cpu;
        rx_boot_pair.totals.starts++;
        rx_boot_pair.guard=0x525958534b53534full ^ rx_boot_pair.totals.starts;
        *guard=rx_boot_pair.guard;
    } else if (cpu!=rx_boot_pair.totals.cpu || *guard!=rx_boot_pair.guard ||
               worker->kernel_stack!=RX_THREAD_BASE ||
               host->kernel_stack!=end-RX_THREAD_BYTES) {
        return -4;
    }
    host->kernel_stack=end-RX_THREAD_BYTES;
    thread_initialize_kernel_state(host);
    machine_set_current_thread(host);
    cdp->cpu_active_stack=host->kernel_stack;
    cdp->cpu_kernel_stack=(uintptr_t)STACK_IKS(host->kernel_stack);
    rx_boot_pair.status=RX_THREAD_WAIT;
    rx_boot_pair.in_worker=true;
    rx_boot_pair.suspended=false;
    rx_boot_pair.totals.switches++;
    thread_t previous=Switch_context(host,NULL,worker);
    int rc=rx_boot_pair.status;
    if (previous!=worker || !rx_on_context(host) || *guard!=rx_boot_pair.guard ||
        rx_boot_pair.in_worker || rx_boot_pair.suspended!=(rc==RX_THREAD_WAIT) ||
        !rx_thread_valid(&rx_boot_pair.totals,cpu,rx_boot_pair.suspended)) rc=-5;
    cdp->cpu_kernel_stack=0;
    cdp->cpu_active_stack=0;
    machine_set_current_thread(THREAD_NULL);
    *out=rx_boot_pair.totals;
    return rc;
}
#endif
