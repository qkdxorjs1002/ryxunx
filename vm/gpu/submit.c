// SPDX-License-Identifier: GPL-2.0-only
/* Linux VM test transport for Mesa Venus. The test owns its render file,
 * so the service thread has exactly the same DRM permissions as the caller.
 * The renderer receives the bytes read back from the actual FKI service.
 * It cannot execute a different message or select a different ioctl or fd. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "drm-uapi/virtgpu_drm.h"
#include "rx_submit.h"

_Static_assert(sizeof(struct rx_exec_args)==sizeof(struct drm_virtgpu_execbuffer),"execbuffer");
_Static_assert(RX_EXEC_OPERATION==DRM_COMMAND_BASE+DRM_VIRTGPU_EXECBUFFER,"operation");
_Static_assert(RX_EXEC_FENCE==VIRTGPU_EXECBUF_FENCE_FD_OUT && RX_EXEC_RING==VIRTGPU_EXECBUF_RING_IDX,"flags");

int ryxunx_virtgpu_submit(int fd, struct drm_virtgpu_execbuffer *args);

struct submission {
    const struct rx_exec_message *request;
    size_t length;
    uint8_t *wire;
    int render, service, fence, result;
};
static pthread_mutex_t exec_lock=PTHREAD_MUTEX_INITIALIZER;
static uint32_t next_id;
static uint64_t completed, bytes, sync_files;

/* The service is single-use to tie its lifetime to a single Mesa call.
 * Only one call at a time can be outstanding on the FKI service channel. */
static void *execute(void *arg)
{
    struct submission *s=arg;
    ssize_t n;
    do { n=read(s->service,s->wire,s->length+8); } while (n<0 && errno==EINTR);
    if (n<8) return NULL;
    /* fki_hostcall prefixes its sequence number. Preserve it on reply. */
    struct rx_exec_message *p=(void *)(s->wire+8);
    struct rx_exec_header reply=s->request->h;
    reply.status=-EPROTO;
    reply.payload_len=0;
    if ((size_t)n==s->length+8 && !memcmp(p,s->request,s->length) &&
        rx_exec_valid(p,s->length)) {
        struct drm_virtgpu_execbuffer a={
            .flags=p->a.flags, .size=p->a.size, .command=p->a.size ? (uintptr_t)(p+1) : 0,
            .ring_idx=p->a.ring_idx, .fence_fd=-1
        };
        int rc;
        do { rc=ioctl(s->render,DRM_IOCTL_VIRTGPU_EXECBUFFER,&a); } while (rc<0 && errno==EINTR);
        reply.status=rc < 0 ? -errno : 0;
        if (!rc && (a.flags&RX_EXEC_FENCE)) {
            if (a.fence_fd<0) reply.status=-EIO;
            else s->fence=a.fence_fd;
        }
    }
    memcpy(s->wire+8,&reply,sizeof(reply));
    do { n=write(s->service,s->wire,sizeof(reply)+8); } while (n<0 && errno==EINTR);
    s->result=n==(ssize_t)sizeof(reply)+8 ? reply.status : -EIO;
    return NULL;
}

int ryxunx_virtgpu_submit(int fd, struct drm_virtgpu_execbuffer *args)
{
    if (!args || (!!args->command != !!args->size) ||
        args->size>RX_EXEC_MAX-sizeof(struct rx_exec_args) ||
        (uintptr_t)args->command > UINTPTR_MAX - args->size ||
        args->num_out_syncobjs || args->num_in_syncobjs || args->syncobj_stride ||
        args->num_bo_handles || args->bo_handles || args->in_syncobjs || args->out_syncobjs) {
        if (args)
            fprintf(stderr,"RX FAIL execbuffer flags=%u size=%u ring=%u bo=%u in=%u out=%u stride=%u\n",
                    args->flags,args->size,args->ring_idx,args->num_bo_handles,
                    args->num_in_syncobjs,args->num_out_syncobjs,args->syncobj_stride);
        errno=EOPNOTSUPP;
        return -1;
    }
    pthread_mutex_lock(&exec_lock);
    int rc=-ENOMEM, target=-1;
    size_t length=sizeof(struct rx_exec_message)+args->size;
    struct rx_exec_message *p=calloc(1,length);
    struct submission s={.request=p,.length=length,.render=fd,.service=-1,.fence=-1,.result=-EIO};
    s.wire=malloc(length+8);
    if (!p || !s.wire) goto out;
    if (!++next_id) ++next_id;
    p->h=(struct rx_exec_header){
        .magic=RX_EXEC_MAGIC,.op=RX_EXEC_IOCTL,.client=next_id,.arg0=RX_EXEC_OPERATION,
        .payload_len=length-sizeof(p->h)
    };
    p->a=(struct rx_exec_args){
        .flags=args->flags,.size=args->size,.command=args->size ? sizeof(p->a) : 0,
        .fence=-1,.ring_idx=args->ring_idx
    };
    if (!rx_exec_valid(p,length)) { rc=-EOPNOTSUPP; goto out; }
    if (args->size) memcpy(p+1,(const void *)(uintptr_t)args->command,args->size);
    target=open("/dev/ryxunx-submit",O_WRONLY|O_CLOEXEC|O_NOFOLLOW);
    if (target<0) { rc=-errno; goto out; }
    s.service=open("/dev/xnu-hostcall",O_RDWR|O_CLOEXEC|O_NOFOLLOW);
    if (s.service<0) { rc=-errno; goto out; }
    pthread_t worker;
    rc=-pthread_create(&worker,NULL,execute,&s);
    if (rc) goto out;
    ssize_t sent=write(target,p,length);
    rc=sent<0 ? -errno : (size_t)sent!=length ? -EIO : 0;
    /* A rejected request never reaches the blocked reader. */
    if (rc) pthread_cancel(worker);
    pthread_join(worker,NULL);
    if (!rc) rc=s.result;
    if (!rc) {
        args->fence_fd=s.fence;
        ++completed;
        bytes+=args->size;
        sync_files+=(s.fence>=0);
        s.fence=-1;
    }
out:
    if (s.fence>=0) close(s.fence);
    if (s.service>=0) close(s.service);
    if (target>=0) close(target);
    free(s.wire);
    free(p);
    pthread_mutex_unlock(&exec_lock);
    if (rc) {
        fprintf(stderr,"RX FAIL Venus submit error=%d\n",rc);
        errno=-rc;
        return -1;
    }
    return 0;
}

/* The Linux test ICD is loaded only by the dedicated VM. No file paths,
 * command bytes, memory contents or device identifiers in its metrics. */
__attribute__((destructor)) static void report_submissions(void)
{
    if (completed)
        fprintf(stderr,"RX DRM submitted calls=%llu bytes=%llu fences=%llu\n",
                (unsigned long long)completed,(unsigned long long)bytes,
                (unsigned long long)sync_files);
}
