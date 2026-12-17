// SPDX-License-Identifier: APSL-2.0
/* Immutable snapshots for IOKit readers. A writer updates from the
 * cooperative platform context, never from an IOKit timer. Atomic words
 * make every concurrent read well-defined even across a failed retry. */
#include <stdint.h>
#include "rx_battery.h"
_Static_assert(sizeof(struct rx_battery)==64 && sizeof(unsigned int)==4,"battery ABI");
static uint64_t power_sequence;
static uint32_t power_words[sizeof(struct rx_battery)/4];

__attribute__((used,noinline)) static int
rx_fki_battery_publish(const struct rx_battery *state)
{
    if (!rx_battery_valid(state)) return -22;
    uint64_t seq = __atomic_load_n(&power_sequence,__ATOMIC_ACQUIRE);
    if ((seq&1) || seq >= UINT64_MAX-1 ||
        !__atomic_compare_exchange_n(&power_sequence,&seq,seq+1,0,
                                     __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return -16;
    for (unsigned i=0;i<sizeof(power_words)/4;++i) {
        uint32_t word;
        __builtin_memcpy(&word, (const unsigned char *)state+4*i, 4);
        __atomic_store_n(&power_words[i],word,__ATOMIC_RELEASE);
    }
    __atomic_store_n(&power_sequence,seq+2,__ATOMIC_RELEASE);
    return 0;
}

int ryxunx_power_read(struct rx_battery *state, unsigned int bytes);
int
ryxunx_power_read(struct rx_battery *state, unsigned int bytes)
{
    if (!state || bytes!=sizeof(*state)) return -22;
    for (unsigned attempt=0;attempt<4;attempt++) {
        uint64_t before = __atomic_load_n(&power_sequence,__ATOMIC_ACQUIRE);
        if (!before) return -19;
        if (before&1) continue;
        struct rx_battery snapshot;
        for (unsigned i=0;i<sizeof(power_words)/4;++i) {
            uint32_t word = __atomic_load_n(&power_words[i],__ATOMIC_ACQUIRE);
            __builtin_memcpy((unsigned char *)&snapshot+4*i,&word,4);
        }
        if (before==__atomic_load_n(&power_sequence,__ATOMIC_ACQUIRE)) {
            *state = snapshot;
            return 0;
        }
    }
    return -11;
}
