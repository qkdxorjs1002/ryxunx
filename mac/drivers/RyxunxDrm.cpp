// SPDX-License-Identifier: APSL-2.0
/* Intel GPU discovery. A successful start publishes actual Venus capabilities,
 * not an accelerator user client or a claim of Metal support. */
#include <IOKit/IOService.h>
#include <mach/kmod.h>
#include "ryxunx_venus.h"

extern "C" long linux64_hostcall(const void *, unsigned long, void *, unsigned long);

static_assert(sizeof(xnudrm_hdr)==40 && sizeof(rx_venus_message)==224,"XnuDrm format");

class RyxunxDrm : public IOService {
    OSDeclareDefaultStructors(RyxunxDrm)
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        rx_venus_status report;
        if (rx_venus_probe(linux64_hostcall,&report) || !rx_venus_valid(&report) ||
            !setProperty("RyxunxVirtGPUFeatures",report.features,32) ||
            !setProperty("RyxunxCapsets",report.capsets,32) ||
            !setProperty("RyxunxVenusWire",report.wire,32) ||
            !setProperty("RyxunxVenusProtocol",report.protocol,32) ||
            !setProperty("RyxunxVulkanXML",report.xml,32)) {
            IOService::stop(provider);
            return false;
        }
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(RyxunxDrm,IOService)
extern "C" {
kern_return_t native_kext_start(kmod_info_t *, void *) { return KERN_SUCCESS; }
kern_return_t native_kext_stop(kmod_info_t *, void *) { return KERN_SUCCESS; }
}
