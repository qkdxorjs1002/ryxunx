/* SPDX-License-Identifier: APSL-2.0 */
/* Included by the hosted pmCPU.c. The Linux PM notifier has stopped
 * every XNU CPU in machine_idle with interrupts disabled. A reset TSC
 * makes it unsafe to read mach_absolute_time() until CPU 0 republishes
 * the nanotime pair to both the kernel and the userspace commpage.
 *
 * XNU remains logically running while the host suspends its devices, as
 * in a paused VM. Account for that elapsed interval exactly once using
 * Linux CLOCK_BOOTTIME, including across a virtual firmware reset. */
static inline void
rx_host_idle(struct xnulinux_x86_host *host)
{
	if (host->version < 14) {
		host->idle();
		return;
	}
	unsigned int cpu = host->cpu_id();
	if (cpu == 0 && !__atomic_load_n(&host->resume_clock.ready, __ATOMIC_RELAXED)) {
		__atomic_store_n(&host->resume_clock.ready, 1u, __ATOMIC_RELEASE);
	}
	unsigned int old = __atomic_load_n(&host->resume_clock.generation, __ATOMIC_ACQUIRE);
	host->idle();
	unsigned int seq = __atomic_load_n(&host->resume_clock.generation, __ATOMIC_ACQUIRE);
	if (old == seq) {
		return;
	}

	if (cpu == 0) {
		pal_rtc_nanotime_t *clock = &pal_rtc_nanotime_info;
		uint64_t cycles = host->resume_clock.park_tsc;
		uint64_t elapsed = host->resume_clock.elapsed_ns;
		if (cycles < clock->tsc_base) {
			panic("ryxunx: invalid pre-sleep clock");
		}
		uint64_t delta = _rtc_tsc_to_nanoseconds(cycles - clock->tsc_base, clock);
		uint64_t base = clock->ns_base;
		if (__builtin_add_overflow(base, delta, &base) ||
		    __builtin_add_overflow(base, elapsed, &base) || base >> 63) {
			panic("ryxunx: invalid resumed uptime");
		}
		rtc_nanotime_init(base);
		__atomic_store_n(&host->resume_clock.ack, seq, __ATOMIC_RELEASE);
	} else {
		/* The old kernel clock is invalid. Use raw cycle deltas for
		 * a bounded rendezvous, without consulting any nanotime API. */
		uint64_t start = rdtsc64();
		while (__atomic_load_n(&host->resume_clock.ack, __ATOMIC_ACQUIRE) != seq) {
			__asm__ volatile ("pause" ::: "memory");
			if (rdtsc64() - start > tscFreq) {
				panic("ryxunx: resume clock rendezvous timeout");
			}
		}
	}
	rtc_timer_start();
}
