// SPDX-License-Identifier: GPL-2.0-only
// QEMU q35 with modern ACPI CPU hotplug (hw/acpi/cpu.c). Only describe
// the virtual processors in this VM. Never install on the host firmware.
DefinitionBlock ("", "SSDT", 2, "RYXUNX", "VMCPU", 1) {
    External (\_SB.CPUS.C000, ProcessorObj)
    Scope (\_SB.CPUS.C000) {
        // Apple's ACPI device properties method. The stock VMPlatformPlugin
        // matches IOCPUNumber=0 and plugin-type=2 on the parent ACPI node.
        Method (_DSM, 4, NotSerialized) {
            If (LEqual (Arg0, ToUUID ("a0b5b7c6-1318-441c-b0c9-fe695eaf949b"))) {
                If (LEqual (Arg2, Zero)) {
                    Return (Buffer (One) {0x03})
                }
                If (LEqual (Arg2, One)) {
                    Return (Package (0x02) {"plugin-type", 0x02})
                }
            }
            Return (Buffer (One) {0x00})
        }
    }
}
