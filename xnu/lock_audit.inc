/* SPDX-License-Identifier: APSL-2.0 */
/* Development-only lock accounting for the first 4095 kernel thread IDs.
 * No allocation, file I/O, process arguments, raw handles or addresses in
 * the output. The original assertion and accounting stay authoritative. */
#if !XNULINUX_X86 || !MACH_ASSERT || !DEVELOPMENT
#error This diagnostic needs a hosted DEVELOPMENT build with assertions
#endif
#include <pexpert/pexpert.h>

struct rx_pending_lock {
    const void *lock;
    int32_t offset;
};
struct rx_lock_window {
    struct rx_pending_lock slots[16];
    bool overflow;
};
static struct rx_lock_window rx_lock_windows[4096];

static inline void
rx_record_rw(thread_t th, const void *lock, bool add, uintptr_t site)
{
    uint64_t tid = th->thread_id;
    if (tid == 0 || tid >= 4096 || !lock) {
        return;
    }
    struct rx_lock_window *state = &rx_lock_windows[tid];
    if (add) {
        for (int i = 0; i < 16; ++i) {
            if (state->slots[i].lock == NULL) {
                state->slots[i].offset = (int32_t)(site - vm_kernel_stext);
                state->slots[i].lock = lock;
                return;
            }
        }
        state->overflow = true;
    } else {
        for (int i = 15; i >= 0; --i) {
            if (state->slots[i].lock == lock) {
                state->slots[i].lock = NULL;
                return;
            }
        }
    }
}

/* The BSD view of thread_t is opaque. Read its state on the Mach side. */
void rx_audit_unix_return(thread_t, unsigned, int);
void
rx_audit_unix_return(thread_t th, unsigned syscode, int error)
{
    if (th->rwlock_count) {
        kprintf("RX LOCK unix=%u count=%u rc=%d\n",
            syscode, th->rwlock_count, error);
    }
}

void rx_explain_rw(thread_t);
void
rx_explain_rw(thread_t th)
{
    struct rw_lock_debug *dbg = &th->rw_lock_held;
    uint64_t tid = th->thread_id;
    kprintf("RX LOCK total=%u saved=%u acquired=%u overflow=%u\n",
        th->rwlock_count, (unsigned)dbg->rwld_locks_saved,
        dbg->rwld_locks_acquired, (unsigned)dbg->rwld_overflow);
    for (unsigned i = 0; i < LCK_RW_EXPECTED_MAX_NUMBER; ++i) {
        struct rw_lock_debug_entry *e = &dbg->rwld_locks[i];
        if (e->rwlde_lock) {
            kprintf("RX LOCK debug offset=%d mode=%d\n",
                e->rwlde_caller_packed, (int)e->rwlde_mode_count);
        }
    }
    if (tid == 0 || tid >= 4096) {
        kprintf("RX LOCK outside diagnostic window\n");
        return;
    }
    struct rx_lock_window *state = &rx_lock_windows[tid];
    if (state->overflow) {
        kprintf("RX LOCK diagnostic window overflow\n");
    }
    for (unsigned i = 0; i < 16; ++i) {
        if (state->slots[i].lock) {
            kprintf("RX LOCK remaining=%u offset=%d\n", i, state->slots[i].offset);
        }
    }
}
