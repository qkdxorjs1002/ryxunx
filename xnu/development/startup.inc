/* SPDX-License-Identifier: APSL-2.0 */
/* Compiled into the OPEN, DISKLESS test kernel only. The stock collection
 * and the KDK path keep Apple's provider. Normal XNU registration and
 * startup consumers are not altered or skipped. */
#if !DEVELOPMENT || !defined(__x86_64__)
#error "This provider is for the Intel DEVELOPMENT VM only"
#endif
#include <kern/startup.h>
#include <pexpert/pexpert.h>
#include <i386/cpuid.h>

__attribute__((used)) static unsigned int rx_provider_ready;

__startup_func static void
rx_development_provider(void)
{
    unsigned int mode = 0;
    if (!PE_parse_boot_argn("ryxunx_diskless",&mode,sizeof(mode)) || mode != 1 ||
        !(cpuid_features() & CPUID_FEATURE_VMM))
        panic("ryxunx: standalone provider requires the diskless development VM");
    if (corecrypto_start(NULL,NULL) != KERN_SUCCESS)
        panic("ryxunx: development crypto provider registration failed");
    rx_provider_ready = 1;
    printf("RX PROVIDER ryxunx-diskless-only selftest=passed\n");
}
STARTUP(EARLY_BOOT, STARTUP_RANK_FIRST, rx_development_provider);
