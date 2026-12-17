// SPDX-License-Identifier: GPL-2.0-only
// Private Q35 test fixture. PCI slot 13 BAR2 supplies five read-only
// telemetry registers to the ACPI methods, in mWh, mW and mV.
DefinitionBlock ("", "SSDT", 2, "RYXUNX", "VMPOWER", 2) {
    External (\_SB.PCI0, DeviceObj)
    Scope (\_SB.PCI0) {
        Device (RXPR) {
            Name (_ADR, 0x000D0000)
            // The guest verifies the entire BAR fits in 32 bits before
            // loading the AC and battery drivers on the Q35 DSDT.
            OperationRegion (PCIR, PCI_Config, 0x18, 4)
            Field (PCIR, DWordAcc, NoLock, Preserve) {
                BARL, 32
            }
            Method (BASE, 0) {
                Return (And (BARL, 0xFFFFFFF0))
            }
            OperationRegion (TELE, SystemMemory, BASE (), 20)
            Field (TELE, DWordAcc, NoLock, Preserve) {
                ACON, 32, STAT, 32, RATE, 32, RMNG, 32, VOLT, 32
            }
        }
    }
    Scope (\_SB) {
        Device (RXAC) {
            Name (_HID, "ACPI0003")
            Name (_UID, One)
            Name (_STA, 0x0F)
            Method (_PSR, 0) { Return (\_SB.PCI0.RXPR.ACON) }
        }
        Device (BAT0) {
            Name (_HID, EisaId ("PNP0C0A"))
            Name (_UID, Zero)
            Name (_STA, 0x1F)
            Method (_BIF, 0) {
                Return (Package () {
                    0, 50000, 48000, 1, 11500, 5000, 2000, 1, 1,
                    "Test Battery", "TEST", "Li-Ion", "QEMU"
                })
            }
            Method (_BST, 0, Serialized) {
                Local0 = Package (4) { Zero, Zero, Zero, Zero }
                Local0 [0] = \_SB.PCI0.RXPR.STAT
                Local0 [1] = \_SB.PCI0.RXPR.RATE
                Local0 [2] = \_SB.PCI0.RXPR.RMNG
                Local0 [3] = \_SB.PCI0.RXPR.VOLT
                Return (Local0)
            }
        }
    }
}
