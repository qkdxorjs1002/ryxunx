// SPDX-License-Identifier: GPL-2.0-only
/* Optional second DRM/KMS scanout for the same logical desktop. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include "panel.h"
#include "mirror.h"

struct sink {
    int fd, owns_fd, enabled;
    uint32_t connector, crtc, handle, fb, pitch;
    uint32_t *pixels, *samples;
    size_t bytes;
    unsigned int input_w, input_h;
    drmModeCrtc *saved;
    drmModeModeInfo mode;
    struct rx_fit fit;
};

static struct sink out = {.fd=-1};

static uint32_t encoder_crtc(int fd, const drmModeConnector *c)
{
    drmModeEncoder *enc = c->encoder_id ? drmModeGetEncoder(fd, c->encoder_id) : NULL;
    if (!enc) return 0;
    uint32_t id = enc->crtc_id;
    drmModeFreeEncoder(enc);
    return id;
}

/* Never take the primary panel's CRTC or disconnect another connector.
 * Prefer the output's current routing, otherwise a disabled CRTC. */
static drmModeCrtc *choose_crtc(int fd, drmModeRes *res, drmModeConnector *c,
                               uint32_t avoid)
{
    uint32_t current = encoder_crtc(fd, c), allowed = 0;
    for (int i=0; i<c->count_encoders; ++i) {
        drmModeEncoder *e = drmModeGetEncoder(fd, c->encoders[i]);
        if (e) {
            allowed |= e->possible_crtcs;
            drmModeFreeEncoder(e);
        }
    }
    for (int i=0; i<res->count_crtcs && i<32; ++i) {
        uint32_t id = res->crtcs[i];
        if (!(allowed & (1U<<i)) || id == avoid || (current && current != id))
            continue;
        int used = 0;
        for (int j=0; j<res->count_connectors && !used; ++j) {
            if (res->connectors[j] == c->connector_id) continue;
            drmModeConnector *other = drmModeGetConnectorCurrent(fd, res->connectors[j]);
            if (!other) { used = 1; break; }
            used = encoder_crtc(fd, other) == id;
            drmModeFreeConnector(other);
        }
        if (used) continue;
        drmModeCrtc *crtc = drmModeGetCrtc(fd,id);
        if (!crtc) continue;
        if (!crtc->mode_valid || current == id) return crtc;
        drmModeFreeCrtc(crtc);
    }
    return NULL;
}

void rx_mirror_release(void)
{
    if (out.fd < 0) return;
    if (out.enabled) {
        drmModeCrtc *prev = out.saved;
        int result;
        if (prev->mode_valid && prev->buffer_id)
            result = drmModeSetCrtc(out.fd, out.crtc, prev->buffer_id, prev->x, prev->y,
                                    &out.connector,1,&prev->mode);
        else
            result = drmModeSetCrtc(out.fd, out.crtc, 0, 0, 0, NULL, 0, NULL);
        if (result && errno != ENODEV && errno != ENOENT)
            fprintf(stderr,"xnu-vt: secondary output restore failed (%d)\n",errno);
    }
    if (out.saved) drmModeFreeCrtc(out.saved);
    if (out.pixels) munmap(out.pixels,out.bytes);
    if (out.fb) drmModeRmFB(out.fd, out.fb);
    if (out.handle) {
        struct drm_mode_destroy_dumb del = {.handle=out.handle};
        drmIoctl(out.fd,DRM_IOCTL_MODE_DESTROY_DUMB,&del);
    }
    if (out.owns_fd) {
        drmDropMaster(out.fd);
        close(out.fd);
    }
    free(out.samples);
    out = (struct sink){.fd=-1};
}

static int enable(void)
{
    uint32_t w = out.mode.hdisplay, h = out.mode.vdisplay;
    struct drm_mode_create_dumb m = {.width=w,.height=h,.bpp=32};
    if (!w || !h || w>8192 || h>8192 || drmIoctl(out.fd,DRM_IOCTL_MODE_CREATE_DUMB,&m))
        return -1;
    out.handle = m.handle;
    if (m.pitch < w*4 || m.pitch%4 || m.size < (uint64_t)m.pitch*h) return -1;
    out.bytes = m.size;
    out.pitch = m.pitch;
    if (drmModeAddFB(out.fd,w,h,24,32,m.pitch,m.handle,&out.fb)) return -1;
    struct drm_mode_map_dumb map = {.handle=m.handle};
    if (drmIoctl(out.fd,DRM_IOCTL_MODE_MAP_DUMB,&map)) return -1;
    void *p = mmap(NULL,m.size,PROT_READ|PROT_WRITE,MAP_SHARED,out.fd,map.offset);
    if (p == MAP_FAILED) return -1;
    out.pixels = p;
    memset(p,0,m.size);
    out.fit = rx_fit_mode(out.input_w,out.input_h,w,h);
    if (!out.fit.width || !out.fit.height) return -1;
    out.samples = calloc(out.fit.width,sizeof(*out.samples));
    if (!out.samples) return -1;
    for (unsigned x=0; x<out.fit.width; x++)
        out.samples[x] = rx_sample(x,out.input_w,out.fit.width);
    if (drmModeSetCrtc(out.fd,out.crtc,out.fb,0,0,&out.connector,1,&out.mode))
        return -1;
    out.enabled = 1;
    fprintf(stderr,"xnu-vt: mirror %ux%u %u mHz fit=%ux%u+%u+%u\n",w,h,rx_millihz(&out.mode),
            out.fit.width,out.fit.height,out.fit.left,out.fit.top);
    return 0;
}

static int supported(const drmModeConnector *c, const drmModeModeInfo *m)
{
    if (!c || c->connection != DRM_MODE_CONNECTED) return 0;
    for (int i=0; i<c->count_modes; ++i) {
        const drmModeModeInfo *n = &c->modes[i];
        if (m->clock == n->clock && m->hdisplay == n->hdisplay && m->vdisplay == n->vdisplay &&
            m->htotal == n->htotal && m->vtotal == n->vtotal && m->flags == n->flags)
            return 1;
    }
    return 0;
}

int rx_mirror_probe(const struct rx_mirror_request *request, int primary,
                    uint32_t active_conn, uint32_t active_crtc,
                    unsigned int width, unsigned int height)
{
    if (!request->name) return 0;
    if (out.enabled) {
        drmModeConnector *c = drmModeGetConnector(out.fd,out.connector);
        int keep = supported(c,&out.mode) && out.input_w == width && out.input_h == height;
        if (c) drmModeFreeConnector(c);
        if (keep) return 0;
        rx_mirror_release();
        fprintf(stderr,"xnu-vt: mirror detached\n");
    }
    int fd = primary;
    if (request->card) {
        fd = open(request->card,O_RDWR|O_CLOEXEC|O_NOFOLLOW);
        if (fd < 0) return 0;
        if (drmSetMaster(fd)) { close(fd); return 0; }
    }
    out.fd = fd;
    out.owns_fd = fd != primary;
    drmModeRes *res = drmModeGetResources(fd);
    if (res) {
        for (int i=0; i<res->count_connectors && !out.connector; ++i) {
            if (fd == primary && res->connectors[i] == active_conn) continue;
            drmModeConnector *c = drmModeGetConnector(fd,res->connectors[i]);
            if (!c) continue;
            char name[64];
            snprintf(name,sizeof(name),"%s-%u",drmModeGetConnectorTypeName(c->connector_type),
                     c->connector_type_id);
            if (c->connection == DRM_MODE_CONNECTED && !strcmp(name,request->name)) {
                const drmModeModeInfo *m = rx_mode(c->modes,c->count_modes,request->width,
                                                    request->height,request->hz);
                if (m && (out.saved = choose_crtc(fd,res,c,fd == primary ? active_crtc : 0))) {
                    out.mode = *m;
                    out.crtc = out.saved->crtc_id;
                    out.connector = c->connector_id;
                }
            }
            drmModeFreeConnector(c);
        }
        drmModeFreeResources(res);
    }
    out.input_w = width;
    out.input_h = height;
    if (out.connector && !enable()) return 1;
    if (out.connector) fprintf(stderr,"xnu-vt: mirror could not activate (%d)\n",errno);
    rx_mirror_release();
    return 0;
}

/* Consume unrotated logical pixels. Rotation belongs to the internal
 * panel only. The secondary head can have its own pitch and timings. */
void rx_mirror_frame(const void *src, size_t pitch, uint32_t top, uint32_t end)
{
    if (!out.enabled || pitch < (size_t)out.input_w*4) return;
    const struct rx_fit *f = &out.fit;
    uint32_t first = f->height, last = 0;
    for (uint32_t y=0; y<f->height; ++y) {
        uint32_t sy = rx_sample(y,out.input_h,f->height);
        if (sy < top || sy >= end) continue;
        if (first == f->height) first = y;
        last = y+1;
        const uint32_t *s = (const uint32_t *)((const uint8_t *)src+sy*pitch);
        uint32_t *d = out.pixels+(size_t)(y+f->top)*(out.pitch/4)+f->left;
        if (f->width == out.input_w)
            memcpy(d,s,f->width*4);
        else
            for (uint32_t x=0; x<f->width; ++x) d[x] = s[out.samples[x]];
    }
    if (first == f->height) return;
    drmModeClip clip = {f->left, f->top+first, f->left+f->width, f->top+last};
    int rc = drmModeDirtyFB(out.fd,out.fb,&clip,1);
    if (rc && rc != -ENOSYS) {
        fprintf(stderr,"xnu-vt: mirror flush failed (%d)\n",rc);
        rx_mirror_release();
    }
}
