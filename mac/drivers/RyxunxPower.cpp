// SPDX-License-Identifier: APSL-2.0
/* x86_64 Tahoe IOKit consumer of the Linux system pack. The provider
 * owns its event source and removes properties on missing measurements. */
#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/c++/OSDictionary.h>
#include <mach/kmod.h>
#include "rx_battery.h"

extern "C" int ryxunx_power_read(struct rx_battery *, unsigned int);

class RyxunxBattery : public IOPMPowerSource {
    OSDeclareDefaultStructors(RyxunxBattery)
    void forget(const OSSymbol *key) {
        if (key && properties && properties->getObject(key)) {
            properties->removeObject(key);
            removeProperty(key);
            settingsChangedSinceUpdate = true;
        }
    }
public:
    void update(const struct rx_battery &p) {
        if (p.online>=0) setExternalConnected(p.online==1);
        else forget(externalConnectedKey);
        if (!p.online || p.charging==1) setExternalChargeCapable(p.charging==1);
        else forget(externalChargeCapableKey);
        if (p.present>=0) setBatteryInstalled(p.present==1);
        else forget(batteryInstalledKey);
        if (p.charging>=0) setIsCharging(p.charging==1);
        else forget(chargingKey);
        if (p.capacity_source) {
            setMaxCapacity(p.full_mah);
            setCurrentCapacity(p.current_mah);
        } else {
            forget(currentCapacityKey);
            forget(maxCapacityKey);
        }
        if (p.voltage_mv>=0) setVoltage(p.voltage_mv);
        else forget(voltageKey);
        if (p.flags & RX_CURRENT_VALID) setAmperage(p.amperage_ma);
        else forget(amperageKey);
        if (p.minutes>=0) setTimeRemaining(p.minutes);
        else forget(timeRemainingKey);
        if (p.cycles>=0) setCycleCount(p.cycles);
        else forget(cycleCountKey);
        if (p.percent>=0) setProperty("RyxunxChargePercent", p.percent, 32);
        else removeProperty("RyxunxChargePercent");
        setProperty("RyxunxCapacitySource",p.capacity_source,32);
        setProperty("RyxunxMeasurementFlags",p.flags,32);
        updateStatus();
    }
};
OSDefineMetaClassAndStructors(RyxunxBattery,IOPMPowerSource)

class RyxunxPower : public IOService {
    OSDeclareDefaultStructors(RyxunxPower)
    RyxunxBattery *pack = nullptr;
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *timer = nullptr;
    bool attached = false, installed = false;
    static void poll(OSObject *owner,IOTimerEventSource *source) {
        RyxunxPower *self = OSDynamicCast(RyxunxPower,owner);
        if (!self || source != self->timer) return;
        struct rx_battery p;
        if (!ryxunx_power_read(&p,sizeof(p)) && rx_battery_valid(&p))
            self->pack->update(p);
        source->setTimeoutMS(5000);
    }
    void releaseDevices() {
        if (timer) {
            timer->cancelTimeout();
            timer->disable();
            if (installed) loop->removeEventSource(timer);
            installed = false;
            timer->release();
            timer = nullptr;
        }
        if (loop) {
            loop->release();
            loop = nullptr;
        }
        if (pack) {
            if (attached) pack->detach(this);
            attached = false;
            pack->release();
            pack = nullptr;
        }
    }
public:
    bool start(IOService *provider) override {
        struct rx_battery sample;
        if (ryxunx_power_read(&sample,sizeof(sample)) || !rx_battery_valid(&sample) ||
            sample.present < 0 || !IOService::start(provider)) return false;
        pack = new RyxunxBattery;
        if (!pack || !pack->init() || !pack->attach(this)) goto failed;
        attached = true;
        loop = IOWorkLoop::workLoop();
        timer = IOTimerEventSource::timerEventSource(this,poll);
        if (!loop || !timer || loop->addEventSource(timer) != kIOReturnSuccess) goto failed;
        installed = true;
        pack->update(sample);
        if (timer->setTimeoutMS(5000) != kIOReturnSuccess) goto failed;
        pack->registerService();
        registerService();
        return true;
    failed:
        releaseDevices();
        IOService::stop(provider);
        return false;
    }
    void stop(IOService *provider) override {
        releaseDevices();
        IOService::stop(provider);
    }
};
OSDefineMetaClassAndStructors(RyxunxPower,IOService)

extern "C" {
kern_return_t native_kext_start(kmod_info_t *, void *) {
    struct rx_battery p;
    return !ryxunx_power_read(&p,sizeof(p)) && rx_battery_valid(&p) ? KERN_SUCCESS : KERN_FAILURE;
}
kern_return_t native_kext_stop(kmod_info_t *, void *) { return KERN_SUCCESS; }
}
