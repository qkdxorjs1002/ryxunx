// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the XR7 server's real page fingerprints and framing. The only
// simulated part is the GPU status (running, then completed).
#include <assert.h>
#define main unused_renderer_entry
#include "server.c"
#undef main

static uint32_t current;

uint32_t xm2v_command_buffer_status(const Xm2vCommandBuffer *cb)
{
    (void)cb;
    return current;
}

size_t xm2v_command_buffer_error(const Xm2vCommandBuffer *cb, char *out, size_t size)
{
    (void)cb;
    (void)out;
    (void)size;
    return 0;
}

void xm2v_buffer_release(Xm2vBuffer *buf)
{
    (void)buf;
    abort();
}

int main(void)
{
    int pair[2];
    alarm(5);
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    fd = pair[0];
    uint64_t id = 4, word = 0x3894721a3a215913ULL, hash = 0;
    struct sbuf b = {.mem = (uint8_t *)&word, .len = 8, .hash = &hash, .refs = 1};
    struct sbuf *buf = &b;
    const uint32_t states[] = {3, 5, 4, 4};
    for (unsigned i = 0; i < sizeof states / sizeof *states; ++i) {
        current = states[i];
        ++b.refs;
        answer_status(i + 1, NULL, &id, &buf, 1, true);
        assert(b.refs == 1);
        struct xr_ans a;
        assert(recv(pair[1], &a, sizeof a, MSG_WAITALL) == sizeof a);
        assert(a.req == i + 1 && a.len == (i == 2 ? 48 : 16));
        uint64_t data[6];
        assert(recv(pair[1], data, a.len, MSG_WAITALL) == (ssize_t)a.len);
        assert(data[0] == current && data[1] == 0);
        if (i < 2) assert(!hash);
        if (i == 2) {
            assert(hash == xr_hash(b.mem, b.len));
            assert(data[2] == id && data[3] == 0 && data[4] == 8 && data[5] == word);
        }
    }
    close(pair[0]);
    close(pair[1]);
    puts("RX PASS XR7 timeouts and errors preserve the GPU delta until successful completion");
    return 0;
}
