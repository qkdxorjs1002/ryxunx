// SPDX-License-Identifier: APSL-2.0
/* Native lifecycle and concurrent-use test. The deterministic inputs below
 * exercise Mbed TLS's published self-test only. No secret is logged. */
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <corecrypto/cckprng.h>
#define CC_TEST_USERSPACE 1
#define xc_panic(...) abort()
#include "prng.inc"

enum { CPUS=24, ROUNDS=384 };
static unsigned char snapshots[CPUS][32];
static int32_t entropy(size_t *size, void *out, void *arg)
{
    (void)arg;
    if (*size != 64 || getrandom(out,64,0)!=64) return -1;
    return 1;
}

static void *generate(void *argument)
{
    unsigned int cpu = (unsigned int)(uintptr_t)argument;
    unsigned char buf[258];
    kprng_initgen(&kprng_ctx,cpu);
    for (unsigned int i=0; i<ROUNDS; ++i) {
        buf[0] = 0x9d;
        buf[257] = 0x07;
        if ((i%128)==0) kprng_refresh(&kprng_ctx);
        kprng_generate(&kprng_ctx,cpu,256,buf+1);
        assert(buf[0]==0x9d && buf[257]==0x07);
        assert(i==0 || memcmp(buf+1,snapshots[cpu],32));
        memcpy(snapshots[cpu],buf+1,32);
    }
    mbedtls_platform_zeroize(buf,sizeof(buf));
    return NULL;
}

static void reject(int mode)
{
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        unsigned char buf[257];
        if (mode==0) kprng_generate(&kprng_ctx,CPUS,1,buf);
        if (mode==1) kprng_generate(&kprng_ctx,0,257,buf);
        if (mode==2) kprng_generate(&kprng_ctx,0,1,buf);
        if (mode==3) kprng_reseed(&kprng_ctx,1,buf);
        _exit(1);
    }
    int status;
    assert(waitpid(pid,&status,0)==pid && WIFSIGNALED(status) && WTERMSIG(status)==SIGABRT);
}

int main(void)
{
    unsigned char seed[64], nonce[8];
    assert(mbedtls_ctr_drbg_self_test(0)==0);
    assert(getrandom(seed,sizeof(seed),0)==sizeof(seed));
    assert(getrandom(nonce,sizeof(nonce),0)==sizeof(nonce));
    struct cckprng_ctx single = {0};
    kprng_init(&single,sizeof(seed),seed,sizeof(nonce),nonce,entropy,NULL);
    mbedtls_ctr_drbg_free(&single.drbg);
    kprng_init_with_getentropy(&kprng_ctx,CPUS,sizeof(seed),seed,sizeof(nonce),nonce,entropy,NULL);
    mbedtls_platform_zeroize(seed,sizeof(seed));
    mbedtls_platform_zeroize(nonce,sizeof(nonce));
    for (int i=0;i<4;i++) reject(i);
    pthread_t threads[CPUS];
    for (uintptr_t i=0; i<CPUS; ++i) assert(!pthread_create(threads+i,NULL,generate,(void *)i));
    for (int i=0;i<CPUS;i++) assert(!pthread_join(threads[i],NULL));
    for (int i=0;i<CPUS;i++)
        for (int j=0;j<i;j++) assert(memcmp(snapshots[i],snapshots[j],32));
    mbedtls_platform_zeroize(snapshots,sizeof(snapshots));
    mbedtls_ctr_drbg_free(&kprng_ctx.drbg);
    puts("RX PASS Mbed TLS CTR_DRBG self-test, 24 threads, 9216 requests, 4 rejected");
    return 0;
}
