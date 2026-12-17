// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise the same ABI the Intel Metal plugin links against. The test
 * is a bridge workload; it does not require macOS or a WindowServer. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "xnu_m2v.h"

#define REQUIRE(test) do { if (!(test)) { \
    fprintf(stderr, "RX FAIL bridge %s: %s\n", #test, xm2v_last_error()); \
    return 1; \
} } while (0)

enum { COUNT = 1 << 20, BYTES = COUNT * sizeof(uint32_t) };

static uint32_t word(unsigned int lane, unsigned int round)
{
    uint32_t a = lane * 0x9e3779b9U + 123;
    uint32_t b = 0xaadc0001U - lane;
    if (round >= 1 && lane == 8187) a ^= 0x1000U;
    if (round >= 2 && lane == COUNT-1) b ^= 19;
    return (a ^ (lane * 37U)) + b;
}

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    FILE *input = fopen(argv[1], "rb");
    if (!input) return 2;
    static unsigned char program[1048576];
    size_t length = fread(program, 1, sizeof(program), input);
    if (ferror(input) || length == sizeof(program) || length < 64 || memcmp(program, "MTLB", 4))
        return 2;
    fclose(input);
    Xm2vDevice *dev = xm2v_device_open("libvulkan.so.1", argv[2], argv[3]);
    REQUIRE(dev);
    char name[256] = {0};
    REQUIRE(xm2v_device_name(dev, name, sizeof(name)));
    printf("RX bridge device %.240s\n", name);
    REQUIRE(strstr(name,"890M") && strstr(name,"Radeon"));
    Xm2vLibrary *lib = xm2v_library_new_with_data(dev, program, length);
    REQUIRE(lib && xm2v_library_function_count(lib) == 1);
    REQUIRE(!xm2v_library_new_function(lib,"absent"));
    Xm2vFunction *fn = xm2v_library_new_function(lib,"ryx_words");
    REQUIRE(fn);
    Xm2vComputePipeline *pipe = xm2v_compute_pipeline_new(dev, fn);
    REQUIRE(pipe);
    Xm2vQueue *queue = xm2v_queue_new(dev);
    REQUIRE(queue);
    Xm2vBuffer *buffers[3];
    uint32_t *words[3];
    for (int i=0; i<3; i++) {
        buffers[i] = xm2v_buffer_new(dev, BYTES, 0, NULL);
        REQUIRE(buffers[i]);
        words[i] = xm2v_buffer_contents(buffers[i]);
        REQUIRE(words[i]);
    }
    for (uint32_t i=0; i<COUNT; i++) {
        words[0][i] = i * 0x9e3779b9U + 123;
        words[1][i] = 0xaadc0001U - i;
        words[2][i] = 0xbaadf00dU;
    }
    for (unsigned int round=0; round<3; round++) {
        if (round == 1) words[0][8187] ^= 0x1000U;
        if (round == 2) words[1][COUNT-1] ^= 19;
        words[2][0] = ~word(0,round);
        Xm2vCommandBuffer *cb = xm2v_command_buffer_new(queue);
        REQUIRE(cb && xm2v_command_buffer_status(cb) == 0);
        Xm2vComputeEncoder *enc = xm2v_compute_encoder_new(cb);
        REQUIRE(enc && xm2v_compute_encoder_set_pipeline(enc,pipe));
        for (int i=0; i<3; i++)
            REQUIRE(xm2v_compute_encoder_set_buffer(enc,buffers[i],0,i));
        REQUIRE(xm2v_compute_encoder_dispatch_threads(enc, COUNT, 1, 1, 64, 1, 1));
        REQUIRE(xm2v_compute_encoder_end(enc));
        REQUIRE(xm2v_command_buffer_commit(cb));
        REQUIRE(xm2v_command_buffer_wait_until_completed(cb, 25000));
        REQUIRE(xm2v_command_buffer_status(cb) == 4);
        uint32_t mismatches = 0;
        for (uint32_t i=0; i<COUNT; i++)
            mismatches += words[2][i] != word(i, round);
        printf("RX bridge AIR round=%u words=%u wrong=%u\n",round+1,COUNT,mismatches);
        REQUIRE(!mismatches);
        xm2v_command_buffer_release(cb);
    }
    for (int i=0; i<3; i++) xm2v_buffer_release(buffers[i]);
    xm2v_queue_release(queue);
    xm2v_compute_pipeline_release(pipe);
    xm2v_function_release(fn);
    xm2v_library_release(lib);
    xm2v_device_release(dev);
    puts("RX PASS libxnu_m2v AIR Radeon 890M 3x1048576");
    return 0;
}
