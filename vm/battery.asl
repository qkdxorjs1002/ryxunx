// SPDX-License-Identifier: GPL-2.0-only
// QEMU-only fixture, in mWh and mW. Exercises Linux's ACPI battery driver.
DefinitionBlock ("", "SSDT", 2, "RYXUNX", "VMPOWER", 1) {
    Scope (\_SB) {
        Device (RXAC) {
            Name (_HID, "ACPI0003")
            Name (_UID, One)
            Name (_STA, 0x0F)
            Method (_PSR, 0) { Return (Zero) }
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
            Method (_BST, 0) { Return (Package () {1, 7200, 36000, 11400}) }
        }
    }
}
