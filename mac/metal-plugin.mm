// SPDX-License-Identifier: GPL-2.0-or-later
// One private plug-in inside the test process. The implementation and the
// wire ABI both come from the same pinned XNULinux tree as the renderer.
#include "XnuCpuMetalPlugin.mm"

extern "C" id<MTLDevice> rx_open_renderer(io_service_t service)
{
    if (!service || !IOObjectConformsTo(service, "XnuCpuMetalAccelerator")) return nil;
    // Use the upstream library's explicit backend entry point. No discovery,
    // installation, changes to WindowServer or global device registration.
    id dev = xnu_cpu_metal_open_device_direct(nullptr, nullptr, nullptr, nullptr, service);
    if (!dev || !gXm2vDeviceOpened) return nil;
    char name[256] = {};
    size_t n = xm2v_device_name(gXm2vDeviceOpened, name, sizeof(name));
    if (!n || n >= sizeof(name) || !strstr(name,"Radeon") || !strstr(name,"890M"))
        return nil;
    return (id<MTLDevice>)dev;
}
