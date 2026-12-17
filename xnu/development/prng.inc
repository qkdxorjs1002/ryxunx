/* SPDX-License-Identifier: APSL-2.0 */
/* Standalone development VM only. The hosted kernel uses Linux entropy,
 * while this kernel receives XNU's conditioned boot seed and reseeds,
 * and the machine's RDRAND instruction. The generator and its updates
 * are Mbed TLS's CTR_DRBG implementation. No test seed or fallback. */
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/platform_util.h>
#if CC_TEST_USERSPACE
#include <pthread.h>
#include <cpuid.h>
static pthread_mutex_t rx_rng_lock = PTHREAD_MUTEX_INITIALIZER;
static int rx_enter(void) { return pthread_mutex_lock(&rx_rng_lock); }
static void rx_exit(int old) {
    if (old || pthread_mutex_unlock(&rx_rng_lock)) abort();
}
#else
#include <kern/locks.h>
#include <i386/machine_routines.h>
#include <i386/cpuid.h>
static LCK_GRP_DECLARE(rx_rng_group, "ryxunx development DRBG");
static LCK_SPIN_DECLARE(rx_rng_lock, &rx_rng_group);
static int rx_enter(void) {
    int old = ml_set_interrupts_enabled(FALSE);
    lck_spin_lock(&rx_rng_lock);
    return old;
}
static void rx_exit(int old) {
    lck_spin_unlock(&rx_rng_lock);
    ml_set_interrupts_enabled(old);
}
#endif

struct cckprng_ctx {
    mbedtls_ctr_drbg_context drbg;
    cckprng_getentropy collect;
    void *argument;
    unsigned int generators;
    uint8_t initialized[256];
};
static struct cckprng_ctx kprng_ctx;

/* This callback executes with the DRBG locked. Never call read_random
 * from here: XNU routes it back to kprng_generate after registration. */
static int
rx_machine_entropy(void *arg, unsigned char *out, size_t length)
{
    (void)arg;
    while (length) {
        uint64_t value = 0;
        unsigned char ok = 0;
        for (unsigned int tries=0; tries<16; ++tries) {
            __asm__ volatile("rdrand %0; setc %1" : "=r"(value), "=qm"(ok) :: "cc");
            if (ok) break;
        }
        if (!ok) return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
        size_t take = length < sizeof(value) ? length : sizeof(value);
        memcpy(out,&value,take);
        mbedtls_platform_zeroize(&value,sizeof(value));
        out += take;
        length -= take;
    }
    return 0;
}

static void
kprng_init_with_getentropy(struct cckprng_ctx *ctx, unsigned int max_ngens,
    size_t seed_nbytes, const void *seed, size_t nonce_nbytes, const void *nonce,
    cckprng_getentropy getentropy, void *arg)
{
    if (!max_ngens || max_ngens > sizeof(ctx->initialized) || ctx->generators ||
        !seed || seed_nbytes < 32 || seed_nbytes > 64 || !nonce || !nonce_nbytes ||
        nonce_nbytes > 32 || !getentropy)
        xc_panic("ryxunx: invalid development PRNG initialization");
#if CC_TEST_USERSPACE
    unsigned int a,b,c,d;
    if (!__get_cpuid(1,&a,&b,&c,&d) || !(c & (1U<<30))) abort();
#else
    if (!(cpuid_features() & CPUID_FEATURE_RDRAND))
        xc_panic("ryxunx: required CPU entropy source unavailable");
#endif
    unsigned char material[96];
    memcpy(material,seed,seed_nbytes);
    memcpy(material+seed_nbytes,nonce,nonce_nbytes);
    mbedtls_ctr_drbg_init(&ctx->drbg);
    mbedtls_ctr_drbg_set_entropy_len(&ctx->drbg,48);
    int rc = mbedtls_ctr_drbg_seed(&ctx->drbg,rx_machine_entropy,NULL,
                                  material,seed_nbytes+nonce_nbytes);
    mbedtls_platform_zeroize(material,sizeof(material));
    if (rc) xc_panic("ryxunx: DRBG initialization failed");
    ctx->collect = getentropy;
    ctx->argument = arg;
    ctx->generators = max_ngens;
}

static void
kprng_init(struct cckprng_ctx *ctx, size_t nbytes, const void *seed,
    size_t nonce_nbytes, const void *nonce, cckprng_getentropy collect, void *arg)
{
    kprng_init_with_getentropy(ctx,1,nbytes,seed,nonce_nbytes,nonce,collect,arg);
}

static void
kprng_initgen(struct cckprng_ctx *ctx, unsigned int index)
{
    if (index >= ctx->generators) xc_panic("ryxunx: invalid CPU in DRBG registration");
    int old = rx_enter();
    ctx->initialized[index] = 1;
    rx_exit(old);
}

static void
kprng_reseed(struct cckprng_ctx *ctx, size_t length, const void *data)
{
    if (!ctx->generators || !data || length < 16 || length > 64)
        xc_panic("ryxunx: invalid DRBG reseed input");
    int old = rx_enter();
    int rc = mbedtls_ctr_drbg_reseed(&ctx->drbg,data,length);
    rx_exit(old);
    if (rc) xc_panic("ryxunx: DRBG reseed failed");
}

static void
kprng_refresh(struct cckprng_ctx *ctx)
{
    unsigned char entropy[64];
    size_t size = sizeof(entropy);
    int n = ctx->collect(&size,entropy,ctx->argument);
    if (n < 0 || size > sizeof(entropy))
        xc_panic("ryxunx: kernel entropy source reported an error");
    if (n > 0 && size) kprng_reseed(ctx,size,entropy);
    mbedtls_platform_zeroize(entropy,sizeof(entropy));
}

static void
kprng_generate(struct cckprng_ctx *ctx, unsigned int index, size_t length, void *dst)
{
    if (!dst || index >= ctx->generators || length > CCKPRNG_GENERATE_MAX_NBYTES)
        xc_panic("ryxunx: invalid DRBG request");
    int old = rx_enter();
    int rc = ctx->initialized[index] ? mbedtls_ctr_drbg_random(&ctx->drbg,dst,length) : -1;
    rx_exit(old);
    if (rc) xc_panic("ryxunx: DRBG generate failed");
}

#if !CC_TEST_USERSPACE
/* This is the provider's private generator for direct kext clients. */
void
rx_provider_random(void *out, size_t length)
{
    unsigned char *dst = out;
    while (length) {
        size_t n = length > CCKPRNG_GENERATE_MAX_NBYTES ? CCKPRNG_GENERATE_MAX_NBYTES : length;
        kprng_generate(&kprng_ctx,0,n,dst);
        dst += n;
        length -= n;
    }
}
#endif
