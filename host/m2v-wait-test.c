// SPDX-License-Identifier: GPL-2.0-or-later
// Link the actual XR7 parser and client to a deterministic socketpair peer.
// The peer has one new page, just as changed_pages() consumes a delta once.
#define _GNU_SOURCE
#include <assert.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>

static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static _Thread_local bool observe;
static bool parked;

static int observe_wait(pthread_cond_t *cv, pthread_mutex_t *mu)
{
    if (observe) {
        observe = false;
        pthread_mutex_lock(&gate);
        parked = true;
        pthread_cond_signal(&ready);
        pthread_mutex_unlock(&gate);
    }
    return pthread_cond_wait(cv, mu);
}

#define pthread_cond_wait observe_wait
#include "client.c"
#undef pthread_cond_wait

static int peer;
static const uint64_t result = 0x178364be0a5249f2ULL;

struct call {
    struct xh *cb;
    uint64_t word;
    bool ok;
    pthread_t thread;
};

static void *wait_for_gpu(void *arg)
{
    struct call *c = arg;
    observe = true;
    c->ok = xm2v_command_buffer_wait_until_completed((void *)c->cb, 0);
    if (c->ok) memcpy(&c->word, c->cb->ref[0]->mem, 8);
    return NULL;
}

// No timing heuristic. Both the original client and the fixed client pass
// their first wait site before we check how many requests reached the wire.
static void start(struct call *c, struct xh *cb)
{
    *c = (struct call){.cb = cb};
    pthread_mutex_lock(&gate);
    parked = false;
    assert(!pthread_create(&c->thread, NULL, wait_for_gpu, c));
    while (!parked) pthread_cond_wait(&ready, &gate);
    pthread_mutex_unlock(&gate);
}

static void finish(struct call *c, bool success)
{
    assert(!pthread_join(c->thread, NULL));
    assert(c->ok == success);
    if (success) assert(c->word == result);
}

static struct xh *command(void)
{
    xr_lock();
    struct xh *cb = xr_new(K_Xm2vCommandBuffer, NULL);
    struct xh *buf = xr_new(K_Xm2vBuffer, NULL);
    buf->len = 8;
    buf->mem = calloc(1, 8);
    buf->hash = calloc(1, 8);
    xr_ref_buffer(cb, buf, true);
    cb->committed = true;
    xr_unlock();
    return cb;
}

static void release(struct xh *cb)
{
    xr_lock();
    xr_free(cb->ref[0]);
    xr_free(cb);
    xr_unlock();
}

static bool pending(void)
{
    struct pollfd p = {.fd = peer, .events = POLLIN};
    int n = poll(&p, 1, 0);
    assert(n >= 0);
    return n != 0;
}

static uint64_t request(struct xh *cb, bool wait)
{
    struct xr_hdr h;
    assert(recv(peer, &h, sizeof h, MSG_WAITALL) == sizeof h);
    assert(h.req && h.len == (wait ? 32 : 24));
    assert(h.op == (wait ? OP_xm2v_command_buffer_wait_until_completed :
                           OP_xm2v_command_buffer_status));
    uint64_t payload[4];
    assert(recv(peer, payload, h.len, MSG_WAITALL) == (ssize_t)h.len);
    assert(payload[0] == cb->id);
    assert(payload[1 + wait] == 1 && payload[2 + wait] == cb->ref[0]->id);
    return h.req;
}

static void respond(uint64_t req, struct xh *cb, uint64_t status, bool page)
{
    struct xr_ans a = {req, page ? 48 : 16};
    uint64_t data[] = {status, 0, cb->ref[0]->id, 0, 8, result};
    assert(write(peer, &a, sizeof a) == sizeof a);
    assert(write(peer, data, a.len) == (ssize_t)a.len);
}

static void ask(struct xh *cb)
{
    assert(xm2v_command_buffer_status((void *)cb) == 2);
    xr_lock();
    xr_flush();
    xr_unlock();
}

int main(void)
{
    alarm(15);
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    xr_fd = pair[0];
    peer = pair[1];
    xr_out = malloc(XR_OUT);
    pthread_t reader;
    assert(!pthread_create(&reader, NULL, xr_reader, NULL));

    struct call a, b, c;
    struct xh *cb = command();
    start(&a, cb);
    uint64_t req = request(cb, true);
    start(&b, cb);
    if (pending()) {
        // The first worker captured changed pages but the second acquired
        // the transmit lock first. The caller of b must not see old bytes.
        uint64_t other = request(cb, true);
        respond(other, cb, 4, false);
        assert(!pthread_join(b.thread, NULL));
        bool stale = b.ok && b.word != result;
        respond(req, cb, 4, true);
        finish(&a, true);
        printf("RX FAIL duplicate GPU waits, stale read=%d\n", stale);
        return 1;
    }
    ask(cb);
    assert(!pending());
    // A finite follower has its own deadline. It cannot cancel the owner.
    assert(!xm2v_command_buffer_wait_until_completed((void *)cb, 2));
    assert(!pending());
    // An unrelated submission can make progress even while both wait.
    struct xh *other = command();
    start(&c, other);
    respond(request(other, true), other, 4, true);
    finish(&c, true);
    release(other);
    respond(req, cb, 4, true);
    finish(&a, true);
    finish(&b, true);
    assert(!pending() && xm2v_command_buffer_status((void *)cb) == 4);
    release(cb);

    // The asynchronous poll may be the consumer of the page delta.
    for (unsigned completed = 0; completed < 2; completed++) {
        cb = command();
        ask(cb);
        req = request(cb, false);
        start(&a, cb);
        start(&b, cb);
        assert(!pending());
        respond(req, cb, completed ? 4 : 3, completed);
        if (!completed) {
            req = request(cb, true);
            assert(!pending());
            respond(req, cb, 4, true);
        }
        finish(&a, true);
        finish(&b, true);
        assert(!pending());
        release(cb);
    }

    cb = command();
    start(&a, cb);
    start(&b, cb);
    respond(request(cb, true), cb, 5, false);
    finish(&a, false);
    finish(&b, false);
    assert(!pending() && xm2v_command_buffer_status((void *)cb) == 5);
    release(cb);

    cb = command();
    start(&a, cb);
    start(&b, cb);
    (void)request(cb, true);
    assert(!pending());
    close(peer);
    assert(!pthread_join(reader, NULL));
    finish(&a, false);
    finish(&b, false);
    release(cb);
    close(xr_fd);
    free(xr_out);
    free(xr_free_ids);
    free(xr_tab);
    assert(!rp_waiters && !xr_nwait);
    puts("RX PASS XR7 GPU waits, delta visibility, polling, deadlines, isolation and peer loss");
    return 0;
}
