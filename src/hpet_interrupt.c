/* SPDX-License-Identifier: MPL-2.0 */
#include "hpet_interrupt.h"
#include "hpet.h"
#include <exec/libraries.h>
#define __NOLIBBASE__
#include <proto/interrupt.h>
#include <proto/devicetree.h>

static ULONG readCell(const UBYTE* value)
{
    return ((ULONG)value[0] << 24) | ((ULONG)value[1] << 16) | ((ULONG)value[2] << 8) | value[3];
}

LONG acquireHpetInterrupt(APTR DeviceTreeBase, struct Library* InterruptBase, struct Hpet* hpet,
    struct Interrupt* server, ULONG* comparator, ULONG* irq)
{
    if (!DeviceTreeBase || !InterruptBase || InterruptBase->lib_Version < 1 ||
        (InterruptBase->lib_Version == 1 && InterruptBase->lib_Revision < 9)) {
        return GIC400_ERR_NOT_READY;
    }

    if (!hpet || !server || !comparator || !irq) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    APTR platform = DT_OpenKey((CONST_STRPTR) "/emu68");

    if (!platform) {
        return GIC400_ERR_NOT_READY;
    }

    APTR property = DT_FindProperty(platform, (CONST_STRPTR) "isa-interrupts");
    const UBYTE* isa = property ? DT_GetPropValue(property) : NULL;
    ULONG excluded = 0;
    BOOL valid = isa && DT_GetPropLen(property) == 16 * 12;

    for (unsigned i = 0; valid && i < 16; ++i) {
        ULONG gsi = readCell(isa + i * 12 + 4);

        if (readCell(isa + i * 12) != i || readCell(isa + i * 12 + 8) > 3) {
            valid = FALSE;
        }

        if (gsi < 32) {
            excluded |= 1UL << gsi;
        }
    }

    DT_CloseKey(platform);

    if (!valid) {
        return GIC400_ERR_NOT_READY;
    }

    for (unsigned timer = 0; timer < hpet->comparator_count; ++timer) {
        ULONG routes = hpetComparatorRoutes(hpet, timer) & ~excluded;

        for (unsigned gsi = 0; gsi < 32; ++gsi) {
            if (!(routes & (1UL << gsi))) {
                continue;
            }

            ULONG source = 32 + gsi; // Public PC shared-IRQ namespace: 32 + ACPI GSI.
            // Keep the interrupt controller's shared-input polarity. HPET's
            // active-high output need not reach the I/O APIC uninverted (Intel
            // PCH routes 20..23 are active-low there). The library owns wiring.
            if (AddIntServerEx(source, 16, FALSE, server)) {
                continue;
            }

            if (!configureHpetComparator(hpet, timer, gsi)) {
                *comparator = timer;
                *irq = source;
                return 0;
            }

            if (RemIntServerEx(source, server) || ClearIntPending(source)) {
                __builtin_trap();
            }
        }
    }

    return GIC400_ERR_NOT_READY;
}
