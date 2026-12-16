// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <xf86drm.h>
#include "panel.h"

static void fixture(void)
{
    drmModeModeInfo modes[] = {
        {.hdisplay=1600, .vdisplay=2560, .clock=704990, .htotal=1820, .vtotal=6456,
         .type=DRM_MODE_TYPE_PREFERRED},
        {.hdisplay=1600, .vdisplay=2560, .clock=704990, .htotal=1820, .vtotal=2690},
        {.hdisplay=1920, .vdisplay=1080, .clock=148500, .htotal=2200, .vtotal=1125}
    };
    assert(rx_mode(modes, 3, 1600, 2560, 144) == modes + 1);
    assert(rx_mode(modes, 3, 1600, 2560, 60) == modes);
    assert(!rx_mode(modes, 3, 1600, 2560, 120));
    assert(rx_mode(modes, 3, 1920, 1080, 60) == modes + 2);
    assert(!rx_mode(modes, 3, 2560, 1600, 144));
    modes[1].flags = DRM_MODE_FLAG_INTERLACE;
    assert(!rx_mode(modes, 3, 1600, 2560, 144));
    enum { W=2560, H=1600, P=1616 };
    uint32_t *src = calloc(W * H, 4), *dst = calloc(P * W, 4);
    assert(src && dst);
    for (int i = 0; i < W * H; ++i) src[i] = i + 1;
    rx_scanout(dst, P, src, W, H, 0, H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            assert(dst[P*x + H-1-y] == src[y*W+x]);
    for (int x = 0; x < W; ++x)
        assert(!dst[x*P+H]);
    src[0]=0;
    src[W]=0;
    rx_scanout(dst, P, src, W, H, 1, 2);
    assert(dst[H-1] == 1 && dst[H-2] == 0);
    free(src); free(dst);
    int min[2]={10, 100}, max[2]={110, 300};
    for (int i = 0; i < 4; ++i) {
        double x, y;
        int v[2]={i&1 ? 111 : 9, i&2 ? 301 : 99};
        rx_touch(v, min, max, 1, W, H, &x, &y);
        assert(x == (i&2 ? W-1 : 0) && y == (i&1 ? 0 : H-1));
    }
    puts("RX PASS panel transform=4096000-pixels touch=4-corners timing=144Hz-fixture");
}

/* Query the real connector, including modes exposed by a VM. No modeset. */
int main(int argc, char **argv)
{
    fixture();
    if (argc == 1) return 0;
    int fd = open(argv[1], O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("drm open"); return 1; }
    drmModeRes *res = drmModeGetResources(fd);
    if (!res) { perror("KMS"); return 1; }
    int found = 0;
    for (int i=0; i < res->count_connectors; ++i) {
        drmModeConnector *c = drmModeGetConnector(fd, res->connectors[i]);
        if (!c) continue;
        if (c->connection == DRM_MODE_CONNECTED) {
            const drmModeModeInfo *m = rx_mode(c->modes, c->count_modes, 0, 0, 0);
            if (m) {
                printf("RX KMS connector=%u preferred=%ux%u rate=%u-mHz modes=%d\n",
                       c->connector_id, m->hdisplay, m->vdisplay, rx_millihz(m), c->count_modes);
                if (rx_mode(c->modes, c->count_modes, 2560, 1600, 0) ||
                    rx_mode(c->modes, c->count_modes, 1600, 2560, 0))
                    found = 1;
            }
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);
    close(fd);
    return !found;
}
