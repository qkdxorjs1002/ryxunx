/* SPDX-License-Identifier: APSL-2.0 */
/* Built into IOPlatformExpert.cpp for the diskless Q35 DEVELOPMENT test.
 * This is an interrupt/CPU platform, not an AML interpreter or PCI driver.
 * The normal panic personality remains in the catalogue as a fallback. */
#if !DEVELOPMENT || !defined(__x86_64__)
#error "Unexpected Q35 diagnostic build"
#endif
#include <machine/machine_routines.h>
#include "q35_madt.h"
extern "C" int rx_q35_discover(struct rx_q35_info *);
extern "C" kern_return_t rx_q35_register(void *, uint32_t, uint32_t, processor_t *, int);
extern "C" unsigned int rx_q35_cpu_number(void);
extern "C" void rx_q35_ipi(uint32_t);

class RyxunxQ35CPU : public IOCPU {
    OSDeclareDefaultStructors(RyxunxQ35CPU);
    OSSharedPtr<const OSSymbol> label;
    IOCPUInterruptController *controller;
    uint32_t apicID;
public:
    bool prepare(IOService *nub, IOCPUInterruptController *irq, uint32_t logical, uint32_t apic);
    kern_return_t enroll(int phase);
    void initCPU(bool boot) override;
    void quiesceCPU(void) override;
    void haltCPU(void) override;
    kern_return_t startCPU(vm_offset_t start, vm_offset_t arg) override;
    void signalCPU(IOCPU *target) override;
    const OSSymbol *getCPUName(void) override { return label.get(); }
};

OSDefineMetaClassAndStructors(RyxunxQ35CPU, IOCPU);

bool RyxunxQ35CPU::prepare(IOService *nub, IOCPUInterruptController *irq,
                          uint32_t logical, uint32_t apic)
{
    if (!init()) return false;
    controller = irq;
    apicID = apic;
    label.reset(OSSymbol::withCStringNoCopy(logical ? "Q35 processor" : "Q35 boot processor"),
                OSNoRetain);
    if (!label || !attach(nub) || !IOCPU::start(nub)) return false;
    setCPUNumber(logical);
    return true;
}

kern_return_t RyxunxQ35CPU::enroll(int phase)
{
    return rx_q35_register(this,getCPUNumber(),apicID,&machProcessor,phase);
}

void RyxunxQ35CPU::initCPU(bool boot)
{
    if (getCPUNumber()!=rx_q35_cpu_number())
        panic("ryxunx: unexpected logical CPU in initCPU");
    if (boot) controller->enableCPUInterrupt(this);
    setCPUState(kIOCPUStateRunning);
}

void RyxunxQ35CPU::signalCPU(IOCPU *target)
{
    if (target) rx_q35_ipi(target->getCPUNumber());
}

void RyxunxQ35CPU::quiesceCPU(void)
{
    setCPUState(kIOCPUStateStopped);
}

void RyxunxQ35CPU::haltCPU(void)
{
    /* IOCPUSleepKernel calls processor_sleep for each non-boot CPU.
     * This platform has no AML system sleep support for the BSP. */
    if (getCPUNumber()) setCPUState(kIOCPUStateStopped);
    else IOLog("ryxunx: diskless Q35 system sleep is unsupported\n");
}

kern_return_t RyxunxQ35CPU::startCPU(vm_offset_t, vm_offset_t)
{
    /* Intel cpu_start uses its native INIT/SIPI path, not PE_cpu_start. */
    return KERN_NOT_SUPPORTED;
}

class RyxunxQ35Platform : public IOPlatformExpert {
    OSDeclareDefaultStructors(RyxunxQ35Platform);
    struct rx_q35_info info;
public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool configure(IOService *provider) override;
};

OSDefineMetaClassAndStructors(RyxunxQ35Platform, IOPlatformExpert);

IOService *RyxunxQ35Platform::probe(IOService *provider, SInt32 *score)
{
    if (!provider || !score || strcmp(provider->getName(),"ACPI")) return nullptr;
    int rc = rx_q35_discover(&info);
    if (rc) {
        IOLog("RX Q35 rejected firmware code=%d\n",rc);
        return nullptr;
    }
    return IOPlatformExpert::probe(provider,score);
}

bool RyxunxQ35Platform::configure(IOService *provider)
{
    if (!IOPlatformExpert::configure(provider)) return false;
    IOLog("RX Q35 MADT cpus=%u ioapics=1\n",info.count);
    setProperty("lapic-address",info.lapic_address,32);
    setProperty("ioapic-address",info.ioapic_address,32);
    setProperty("ioapic-id",info.ioapic_id,32);
    setProperty("acpi-enabled-cpus",info.count,32);
    IOPMrootDomain *root = IOService::getPMRootDomain();
    if (root) root->setSleepSupported(kRootDomainSleepNotSupported);

    /* x86 passes a vector number to PE_incoming_interrupt. Reserve all
     * 256 vectors independently of the enabled processor count. */
    ml_set_max_cpus(info.count);
    IOCPUInterruptController *irq = new IOCPUInterruptController;
    if (!irq || irq->initCPUInterruptController(256,info.count)!=kIOReturnSuccess ||
        !irq->attach(this)) panic("ryxunx: Q35 interrupt controller initialization failed");
    irq->registerCPUInterruptController();
    RyxunxQ35CPU *cpus[RX_Q35_CPUS];
    for (uint32_t i=0; i<info.count; ++i) {
        IOPlatformDevice *nub = new IOPlatformDevice;
        if (!nub || !nub->init()) panic("ryxunx: cannot initialize CPU nub %u",i);
        nub->setName("processor");
        nub->setProperty("acpi-uid",info.cpu[i].uid,32);
        nub->setProperty("local-apic-id",info.cpu[i].apic,32);
        if (!nub->attach(this)) panic("ryxunx: cannot attach CPU nub %u",i);
        cpus[i] = new RyxunxQ35CPU;
        if (!cpus[i] || !cpus[i]->prepare(nub,irq,i,info.cpu[i].apic))
            panic("ryxunx: Q35 CPU preparation failed %u",i);
        nub->registerService();
        nub->release();
    }
    for (int pass=0; pass<2; ++pass) {
        for (uint32_t i=0; i<info.count; ++i) {
            kern_return_t rc = cpus[i]->enroll(pass);
            if (rc!=KERN_SUCCESS)
                panic("ryxunx: Q35 CPU enrollment pass=%d index=%u result=%d",pass,i,rc);
        }
        IOLog("RX Q35 CPU pass=%d count=%u\n",pass,info.count);
    }
    unsigned int online = 0;
    for (uint32_t i=0; i<info.count; ++i) {
        if (cpus[i]->getCPUState()==kIOCPUStateRunning) ++online;
        cpus[i]->registerService();
        cpus[i]->release();
    }
    irq->release();
    IOLog("RX Q35 CPU running=%u expected=%u\n",online,info.count);
    return true;
}
