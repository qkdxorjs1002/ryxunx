// SPDX-License-Identifier: GPL-2.0-only
/* Independently query the VM's virtio-gpu file descriptor, then compare
 * against data returned by the public Darwin hostcall and upstream xnudrmd. */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/virtgpu_drm.h>
#include "ryxunx_venus.h"
#include "rx_submit.h"

_Static_assert(DRM_COMMAND_BASE+DRM_VIRTGPU_GETPARAM==RX_VENUS_PARAM,"parameter ioctl");
_Static_assert(RX_EXEC_MAGIC==XNUDRM_MAGIC && RX_EXEC_IOCTL==XNUDRM_IOCTL &&
               RX_EXEC_MAX==XNUDRM_MAX_MSG && sizeof(struct rx_exec_header)==sizeof(struct xnudrm_hdr),
               "submission header");
_Static_assert(DRM_COMMAND_BASE+DRM_VIRTGPU_EXECBUFFER==RX_EXEC_OPERATION &&
               sizeof(struct drm_virtgpu_execbuffer)==sizeof(struct rx_exec_args),"submit ioctl");
_Static_assert(DRM_COMMAND_BASE+DRM_VIRTGPU_GET_CAPS==RX_VENUS_CAPS,"capset ioctl");
_Static_assert(DRM_COMMAND_BASE+DRM_VIRTGPU_CONTEXT_INIT==RX_VENUS_CONTEXT,"context ioctl");
_Static_assert(sizeof(struct drm_virtgpu_getparam)==offsetof(struct rx_venus_param,out),"parameter layout");
_Static_assert(sizeof(struct drm_virtgpu_get_caps)==offsetof(struct rx_venus_caps,values),"capset layout");
_Static_assert(sizeof(struct drm_virtgpu_context_init)==offsetof(struct rx_venus_context,param),"init layout");
_Static_assert(sizeof(struct drm_virtgpu_context_set_param)==16 && VIRTGPU_CONTEXT_PARAM_CAPSET_ID==1,
               "context parameters");
_Static_assert(VIRTGPU_PARAM_3D_FEATURES==1 && VIRTGPU_PARAM_CAPSET_QUERY_FIX==2 &&
               VIRTGPU_PARAM_RESOURCE_BLOB==3 && VIRTGPU_PARAM_HOST_VISIBLE==4 &&
               VIRTGPU_PARAM_CROSS_DEVICE==5 && VIRTGPU_PARAM_CONTEXT_INIT==6 &&
               VIRTGPU_PARAM_SUPPORTED_CAPSET_IDs==7,"parameter IDs");

#define REQUIRE(x) do { if (!(x)) { \
    fprintf(stderr,"RX FAIL Venus comparison line=%d errno=%d\n",__LINE__,errno);exit(1); \
} } while (0)

static struct rx_venus_status query(int fd)
{
    struct rx_venus_status direct={.version=RX_VENUS_VERSION};
    for (unsigned int i=1;i<=7;++i) {
        uint64_t value=0;
        struct drm_virtgpu_getparam param={.param=i,.value=(uintptr_t)&value};
        REQUIRE(ioctl(fd,DRM_IOCTL_VIRTGPU_GETPARAM,&param)==0 && value<=UINT32_MAX);
        if (i==7) direct.capsets=value;
        else if (value) direct.features|=1u<<i;
    }
    unsigned int data[RX_VENUS_CAP_WORDS]={};
    struct drm_virtgpu_get_caps caps={
        .cap_set_id=RX_VENUS_ID,.addr=(uintptr_t)data,.size=sizeof(data)
    };
    REQUIRE(ioctl(fd,DRM_IOCTL_VIRTGPU_GET_CAPS,&caps)==0);
    direct.wire=data[0];
    direct.xml=data[1];
    direct.serialization=data[2];
    direct.protocol=data[3];
    direct.mask_hash=rx_venus_hash(data);
    struct drm_virtgpu_context_set_param sp={
        .param=VIRTGPU_CONTEXT_PARAM_CAPSET_ID,.value=RX_VENUS_ID
    };
    struct drm_virtgpu_context_init ci={.num_params=1,.ctx_set_params=(uintptr_t)&sp};
    REQUIRE(ioctl(fd,DRM_IOCTL_VIRTGPU_CONTEXT_INIT,&ci)==0);
    direct.context=RX_VENUS_ID;
    return direct;
}

static int same_properties(struct rx_venus_status a,struct rx_venus_status b)
{
    return a.features==b.features && a.capsets==b.capsets && a.wire==b.wire &&
           a.xml==b.xml && a.serialization==b.serialization && a.protocol==b.protocol &&
           a.mask_hash==b.mask_hash && a.context==b.context;
}

int main(int argc,char **argv)
{
    struct rx_venus_status guest={};
    int ctl=open("/dev/ryxunx-venus",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    REQUIRE(ctl>=0);
    REQUIRE(read(ctl,&guest,sizeof(guest)-1)<0 && errno==EINVAL);
    REQUIRE(read(ctl,&guest,sizeof(guest))==sizeof(guest));
    REQUIRE(!close(ctl));
    if (argc==2 && !strcmp(argv[1],"absent")) {
        REQUIRE(guest.version==RX_VENUS_VERSION && guest.calls==1 && guest.error==-ENODEV);
        REQUIRE(!guest.context && !guest.features && !guest.mask_hash);
        puts("RX PASS Darwin DRM reports absent service");
        return 0;
    }
    REQUIRE(argc==1);
    printf("RX DRM Darwin calls=%u status=%d features=%#x capsets=%#x wire=%u xml=%u protocol=%u context=%u\n",
           guest.calls,guest.error,guest.features,guest.capsets,guest.wire,guest.xml,guest.protocol,guest.context);
    REQUIRE(rx_venus_valid(&guest));
    int fd=open("/dev/dri/renderD128",O_RDWR|O_CLOEXEC|O_NOFOLLOW);
    REQUIRE(fd>=0);
    char driver[32]={};
    struct drm_version version={.name_len=sizeof(driver)-1,.name=driver};
    REQUIRE(ioctl(fd,DRM_IOCTL_VERSION,&version)==0 && !strcmp(driver,"virtio_gpu"));
    struct rx_venus_status direct=query(fd);
    REQUIRE(!close(fd));
    REQUIRE(same_properties(guest,direct));
    direct.mask_hash^=1;
    REQUIRE(!same_properties(guest,direct));
    puts("RX PASS Darwin DRM Venus calls=11 parameters=7 capset=4 bytes=160 context=matched");
    return 0;
}
