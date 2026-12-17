/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Called from xnu86_main.c, only on the Linux side of a world switch.
 * Suspend belongs to the Linux PM core. Never sleep while executing the
 * foreign kernel or park a vCPU at an arbitrary kernel interrupt.
 * Only machine_idle has the clock handshake before the next XNU tick.
 */
#ifndef RYXUNX_RX_SUSPEND_H
#define RYXUNX_RX_SUSPEND_H
#include <linux/suspend.h>
#include <linux/wait.h>

static DEFINE_SPINLOCK(rx_pm_lock);
static DECLARE_WAIT_QUEUE_HEAD(rx_pm_wait);
static atomic_t rx_pm_parked = ATOMIC_INIT(0);
static bool rx_pm_live;
static bool rx_pm_paused;
static unsigned int rx_pm_round;
static unsigned int rx_pm_epoch;
module_param_named(resume_epoch, rx_pm_epoch, uint, 0400);
MODULE_PARM_DESC(resume_epoch, "Invalidate KMS damage caches after Linux device resume");
static call_single_data_t rx_pm_ipi[MAX_XNU_CPUS];

struct rx_pm_sample {
    u64 cycles;
    u64 boot_ns;
};
static struct rx_pm_sample rx_pm_before[MAX_XNU_CPUS];

static void rx_pm_sample_cpu(void *ptr)
{
    struct rx_pm_sample *s = ptr;
    u64 begin = rdtsc_ordered();
    s->boot_ns = ktime_get_boottime_ns();
    s->cycles = begin + ((rdtsc_ordered() - begin) >> 1);
}

static int rx_pm_measure(bool resume)
{
    unsigned int i;

    for (i = 0; i < active_ncpus; ++i) {
        struct rx_pm_sample after;
        struct rx_pm_sample *before = &rx_pm_before[i];
        int err = smp_call_function_single(vcpus[i].lcpu, rx_pm_sample_cpu,
                                           resume ? &after : before, 1);
        if (err)
            return err;
        if (resume) {
            s64 cycles = (s64)(after.cycles - before->cycles);
            pr_info("RX PM clock cpu=%u tsc_ms=%lld boottime_ms=%llu\n",
                    i, div_s64(cycles, tsc_khz),
                    div_u64(after.boot_ns - before->boot_ns, NSEC_PER_MSEC));
            if (i==0) {
                if (after.boot_ns < before->boot_ns)
                    return -ERANGE;
                WRITE_ONCE(host.resume_clock.park_tsc, before->cycles);
                WRITE_ONCE(host.resume_clock.elapsed_ns, after.boot_ns - before->boot_ns);
            }
        }
    }
    return 0;
}

static void rx_pm_hold(void *unused)
{
    bool park;

    local_irq_enable();
    preempt_enable();
    /* Pair the admission check and increment with cancellation. Otherwise
     * a late caller can be counted in the next suspend epoch. */
    spin_lock(&rx_pm_lock);
    park = rx_pm_requested && !READ_ONCE(stop_all);
    if (park)
        atomic_inc(&rx_pm_parked);
    spin_unlock(&rx_pm_lock);
    if (park) {
        wake_up_all(&rx_pm_wait);
        wait_event(rx_pm_wait, !READ_ONCE(rx_pm_requested));
        atomic_dec(&rx_pm_parked);
        wake_up_all(&rx_pm_wait);
    }
    preempt_disable();
    local_irq_disable();
}

static void rx_pm_checkpoint(struct fxk_cpu *c)
{
    /* FKI runs this callback with a Linux stack, interrupt table, and
     * address space. The thread is bound to the original logical CPU. */
    fki_linux_runs_ext(rx_pm_hold, NULL);
    if (unlikely(!READ_ONCE(stop_all))) {
        u64 deadline = READ_ONCE(c->timer_deadline);
        if (deadline)
            xnu86_arm_timer(c, deadline);
    }
}

static bool rx_pm_busy(void)
{
    unsigned int i;

    if (smp_load_acquire(&hc_req.busy))
        return true;
    for (i = 0; i < ARRAY_SIZE(disk_req); ++i)
        if (smp_load_acquire(&disk_req[i].busy))
            return true;
    return false;
}

static void rx_pm_rearm(void *unused)
{
    /* Preserve the original watchdog budget across sleep and rollback. */
    wd_last_progress = xnu86_progress();
    wd_still = 0;
    if (timeout || stall) {
        hrtimer_start(&watchdog, ms_to_ktime(1000), HRTIMER_MODE_REL_PINNED_HARD);
        if (kick_us)
            hrtimer_start(&kicker, ns_to_ktime((u64)kick_us * NSEC_PER_USEC),
                          HRTIMER_MODE_REL_PINNED_HARD);
    }
}

static int rx_pm_release(void)
{
    int error = 0;

    if (rx_pm_paused) {
        rx_pm_paused = false;
        error = rx_pm_measure(true);
        if (!error) {
            unsigned int i;
            for (i=0; i<active_ncpus; ++i) {
                /* An absolute APIC deadline from the previous TSC epoch
                 * cannot be re-used. XNU re-arms it in rtc_timer_start. */
                WRITE_ONCE(vcpus[i].c->timer_armed, 0);
                WRITE_ONCE(vcpus[i].c->timer_deadline, 0);
            }
            smp_store_release(&host.resume_clock.generation, rx_pm_round);
        }
        if (smp_call_function_single(wd_cpu, rx_pm_rearm, NULL, 1))
            error = -ENXIO;
    }
    spin_lock(&rx_pm_lock);
    WRITE_ONCE(rx_pm_requested, 0);
    spin_unlock(&rx_pm_lock);
    wake_up_all(&rx_pm_wait);
    if (!wait_event_timeout(rx_pm_wait, !atomic_read(&rx_pm_parked), HZ))
        error = -ETIMEDOUT;
    if (!error && rx_pm_round && READ_ONCE(host.resume_clock.generation)==rx_pm_round) {
        unsigned long limit = jiffies + HZ;
        while (smp_load_acquire(&host.resume_clock.ack)!=rx_pm_round) {
            if (time_after_eq(jiffies,limit)) {
                error = -ETIMEDOUT;
                break;
            }
            fki_msleep(1);
        }
        if (!error)
            pr_info("RX PM clock restored round=%u\n",rx_pm_round);
    }
    if (error)
        pr_err("RX FAIL hosted CPU release error=%d\n", error);
    return error;
}

static int rx_pm_prepare(void)
{
    unsigned int i;
    int err = -EBUSY;
    unsigned long limit;

    if (READ_ONCE(stop_all) || !disk_file || !active_ncpus ||
        !cpu_online(wd_cpu) || atomic_read(&rx_pm_parked))
        return -EBUSY;
    if (!smp_load_acquire(&host.resume_clock.ready)) {
        pr_info("RX PM incompatible XNU clock interface\n");
        return -EOPNOTSUPP;
    }
    for (i = 0; i < active_ncpus; ++i)
        if (!READ_ONCE(vcpus[i].in_world) || !cpu_online(vcpus[i].lcpu))
            return -EBUSY;
    spin_lock(&rx_pm_lock);
    WRITE_ONCE(rx_pm_requested, 1);
    spin_unlock(&rx_pm_lock);
    /* Wake idle threads. Busy CPUs must reach an idle upcall or we
     * cancel the request while still in the current clock epoch. */
    for (i = 0; i < active_ncpus; ++i) {
        struct xnu_vcpu *v = &vcpus[i];
        if (READ_ONCE(v->idling) && v->thread)
            wake_up_process(v->thread);
        smp_call_function_single_async(v->lcpu, &rx_pm_ipi[i]);
    }
    if (!wait_event_timeout(rx_pm_wait, atomic_read(&rx_pm_parked)==active_ncpus,
                            msecs_to_jiffies(350)) || READ_ONCE(stop_all))
        goto abort;
    /* Do not let outstanding IO cross device suspend. The workers can
     * still complete now, before the freezer stops userspace services. */
    limit = jiffies + msecs_to_jiffies(600);
    while (rx_pm_busy()) {
        if (time_after_eq(jiffies, limit))
            goto abort;
        fki_msleep(2);
    }
    if (READ_ONCE(stop_all))
        goto abort;
    err = vfs_fsync(disk_file, 0);
    if (err)
        goto abort;
    err = rx_pm_measure(false);
    if (err)
        goto abort;
    hrtimer_cancel(&watchdog);
    hrtimer_cancel(&kicker);
    rx_pm_paused = true;
    for (i = 0; i < active_ncpus; ++i) {
        hrtimer_cancel(&vcpus[i].timer);
        irq_work_sync(&vcpus[i].kick_work);
    }
    if (READ_ONCE(stop_all)) {
        err = -ECANCELED;
        goto abort;
    }
    pr_info("RX PM parked cpus=%u io=idle storage=flushed round=%u\n",
            active_ncpus, ++rx_pm_round);
    return 0;
abort:
    pr_info("RX PM rejected parked=%u cpus=%u error=%d\n",
            atomic_read(&rx_pm_parked), active_ncpus, err);
    rx_pm_release();
    return err;
}

static int rx_pm_notify(struct notifier_block *nb, unsigned long action, void *data)
{
    switch (action) {
    case PM_SUSPEND_PREPARE:
        return notifier_from_errno(rx_pm_prepare());
    case PM_POST_SUSPEND:
        /* Also called if another participant vetoed suspend. Only the
         * Linux success counter can distinguish a resume from rollback. */
        if (READ_ONCE(rx_pm_requested) && !rx_pm_release()) {
            WRITE_ONCE(rx_pm_epoch, rx_pm_round);
            pr_info("RX PM released cpus=%u round=%u\n", active_ncpus, rx_pm_round);
        }
        return NOTIFY_OK;
    case PM_HIBERNATION_PREPARE:
    case PM_RESTORE_PREPARE:
        return notifier_from_errno(-EOPNOTSUPP);
    default:
        return NOTIFY_DONE;
    }
}

static struct notifier_block rx_pm_notifier = { .notifier_call = rx_pm_notify };

static int rx_pm_register(void)
{
    int err;
    unsigned int i;

    for (i = 0; i < active_ncpus; ++i)
        INIT_CSD(&rx_pm_ipi[i], xnu86_kick_remote_fn, NULL);
    err = register_pm_notifier(&rx_pm_notifier);
    rx_pm_live = !err;
    return err;
}

static void rx_pm_unregister(void)
{
    if (rx_pm_live)
        unregister_pm_notifier(&rx_pm_notifier);
    if (READ_ONCE(rx_pm_requested))
        rx_pm_release();
}
#endif
