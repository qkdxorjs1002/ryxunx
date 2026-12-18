// SPDX-License-Identifier: GPL-2.0-or-later
// The explicit opener for the private app test. The implementation and the
// wire ABI both come from the same pinned XNULinux tree as the renderer.
#include <limits.h>
#include "XnuCpuMetalPlugin.mm"

extern "C" id<MTLDevice> rx_open_renderer(io_service_t service)
{
    if (!service || !IOObjectConformsTo(service, "XnuCpuMetalAccelerator")) return nil;
    // This entry point exercises the backend without system discovery.
    id dev = xnu_cpu_metal_open_device_direct(nullptr, nullptr, nullptr, nullptr, service);
    if (!dev || !gXm2vDeviceOpened) return nil;
    char name[256] = {};
    size_t n = xm2v_device_name(gXm2vDeviceOpened, name, sizeof(name));
    if (!n || n >= sizeof(name) || !strstr(name,"Radeon") || !strstr(name,"890M"))
        return nil;
    return (id<MTLDevice>)dev;
}
