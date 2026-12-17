// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise the same ABI the Intel Metal plugin links against. The test
 * is a bridge workload; it does not require macOS or a WindowServer. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "xnu_m2v.h"
#include "target.h"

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

static int render(Xm2vDevice *dev, Xm2vQueue *queue, Xm2vLibrary *lib, int scanout)
{
    /* Raw Metal ABI values, identical to the named enums in mac/check.m. */
    enum { TEX2D=2, BGRA8=80, RENDER_TARGET=4, PRIVATE=32,
           TRIANGLE=3, CLEAR=2, STORE=1, ALL_CHANNELS=15 };
    Xm2vFunction *vs = xm2v_library_new_function(lib,"ryx_vertex");
    Xm2vFunction *fs = xm2v_library_new_function(lib,"ryx_fragment");
    REQUIRE(vs && fs);
    Xm2vRenderPipelineDesc desc = {
        .vertex_function = vs, .fragment_function = fs,
        .color_attachment_count = 1,
        .color_attachments = {{ .pixel_format=BGRA8, .write_mask=ALL_CHANNELS }},
        .sample_count = 1, .rasterization_enabled = true, .input_primitive_topology = TRIANGLE
    };
    Xm2vRenderPipeline *pipeline = xm2v_render_pipeline_new(dev,&desc);
    REQUIRE(pipeline);
    Xm2vTextureDesc tex = {
        .texture_type=TEX2D, .pixel_format=BGRA8, .width=RX_WIDTH, .height=RX_HEIGHT,
        .depth=1, .mipmap_level_count=1, .sample_count=1, .array_length=1,
        .resource_options=PRIVATE, .usage=RENDER_TARGET, .swizzle=XM2V_SWIZZLE_DEFAULT
    };
    Xm2vTexture *target = xm2v_texture_new(dev,&tex);
    REQUIRE(target);
    Xm2vRenderPassDesc pass = {
        .color_attachment_count = 1,
        .color_attachments = {{ .at = { .texture=target, .load_action=CLEAR, .store_action=STORE },
                                .clear_a = 1 }},
        .render_target_array_length = 1, .default_raster_sample_count = 1
    };
    Xm2vBuffer *out = xm2v_buffer_new(dev,RX_STRIDE*RX_HEIGHT,0,NULL);
    REQUIRE(out);
    uint32_t *pixels = xm2v_buffer_contents(out);
    REQUIRE(pixels);
    for (unsigned int round = 0; round < RX_PASSES; ++round) {
        struct rx_clip s = rx_clips[round];
        memset(pixels,0xa5,RX_STRIDE*RX_HEIGHT);
        Xm2vCommandBuffer *cb = xm2v_command_buffer_new(queue);
        REQUIRE(cb);
        Xm2vRenderEncoder *enc = xm2v_render_encoder_new(cb,&pass);
        REQUIRE(enc && xm2v_render_encoder_set_pipeline(enc,pipeline));
        REQUIRE(xm2v_render_encoder_set_scissor(enc,s.x,s.y,s.w,s.h));
        REQUIRE(xm2v_render_encoder_draw_primitives(enc,TRIANGLE,0,3,1,0));
        REQUIRE(xm2v_render_encoder_end(enc));
        Xm2vBlitEncoder *blit = xm2v_blit_encoder_new(cb);
        REQUIRE(blit);
        REQUIRE(xm2v_blit_encoder_copy_texture_to_buffer(blit,target,0,0,0,0,0,
                    RX_WIDTH,RX_HEIGHT,1,out,0,RX_STRIDE,RX_STRIDE*RX_HEIGHT,0));
        REQUIRE(xm2v_blit_encoder_end(blit));
        REQUIRE(xm2v_command_buffer_commit(cb));
        REQUIRE(xm2v_command_buffer_wait_until_completed(cb,25000));
        REQUIRE(xm2v_command_buffer_status(cb) == 4);
        size_t bad = rx_mismatches(pixels,s);
        printf("RX bridge raster pass=%u pixels=%u wrong=%zu\n",round+1,RX_PIXELS,bad);
        if (bad) {
            for (unsigned int i = 0; i < RX_PIXELS; ++i) {
                uint32_t expected = rx_expected(i%RX_WIDTH,i/RX_WIDTH,s);
                if (pixels[i] != expected) {
                    fprintf(stderr,"RX FAIL bridge pixel (%u,%u) value=%08x expected=%08x\n",
                            i%RX_WIDTH,i/RX_WIDTH,pixels[i],expected);
                    break;
                }
            }
            return 1;
        }
        if (scanout && round == 1) {
            /* Pass the returned frame unchanged to the guest VT service.
             * FD 3 is a fresh file opened by the initramfs for this test. */
            FILE *fb = fdopen(3,"wb");
            struct { uint64_t seq; uint32_t width,height; } tail = { 2,RX_WIDTH,RX_HEIGHT };
            REQUIRE(fb);
            REQUIRE(fwrite(pixels,RX_STRIDE,RX_HEIGHT,fb) == RX_HEIGHT);
            REQUIRE(fwrite(&tail,sizeof(tail),1,fb) == 1);
            REQUIRE(!fclose(fb));
        }
        pixels[RX_WIDTH*RX_HEIGHT/2+RX_WIDTH/2] ^= 1;
        REQUIRE(rx_mismatches(pixels,s) == 1);
        xm2v_command_buffer_release(cb);
    }
    xm2v_buffer_release(out);
    xm2v_texture_release(target);
    xm2v_render_pipeline_release(pipeline);
    xm2v_function_release(vs);
    xm2v_function_release(fs);
    puts("RX PASS libxnu_m2v BGRA8 Radeon 890M 3x4096000");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 4 && (argc != 5 || strcmp(argv[4],"--scanout"))) return 2;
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
    REQUIRE(lib && xm2v_library_function_count(lib) == 3);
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
    xm2v_compute_pipeline_release(pipe);
    xm2v_function_release(fn);
    puts("RX PASS libxnu_m2v AIR Radeon 890M 3x1048576");
    if (render(dev,queue,lib,argc == 5)) return 1;
    xm2v_queue_release(queue);
    xm2v_library_release(lib);
    xm2v_device_release(dev);
    return 0;
}
