/* SPDX-License-Identifier: MPL-2.0 */
#include "hpet_interrupt.h"
#include "hpet.h"
#include <exec/libraries.h>
#define __NOLIBBASE__
#include <proto/interrupt.h>
#include "hpet_routes.h"
#include "devicetree_address.h"

// A PCI link can change the polarity of a shared I/O APIC input. Match
// both the controller and its pin, then let its driver decode the trigger.
static BOOL routeFlags(APTR DeviceTreeBase, struct Library* InterruptBase, ULONG source, ULONG* flags)
{
    struct InterruptController* controller;
    ULONG pin;
    struct TagItem get[] = {
        {INTA_Controller, (ULONG)&controller}, {INTA_Line, (ULONG)&pin}, {TAG_DONE, 0}
    };

    if (GetInterruptAttrsA(source, get) != 2 || !controller->ic_Key) {
        return FALSE;
    }

    APTR property = DT_FindProperty(controller->ic_Key, (CONST_STRPTR)"phandle");
    const UBYTE* handle = property ? DT_GetPropValue(property) : NULL;

    if (!handle || DT_GetPropLen(property) != 4) {
        return FALSE;
    }

    APTR root = DT_OpenKey((CONST_STRPTR)"/");

    if (!root) {
        return FALSE;
    }

    // Keep the PC controller's non-ISA default unless firmware describes this input.
    *flags = INTF_ACTIVE_LOW;
    BOOL valid = TRUE;
    APTR host = NULL;

    while ((host = dtFindCompatible(DeviceTreeBase, root, host, "pci-host-ecam-generic"))) {
        APTR map = DT_FindProperty(host, (CONST_STRPTR)"interrupt-map");
        ULONG length = map ? DT_GetPropLen(map) : 0;
        const UBYTE* data = length ? DT_GetPropValue(map) : NULL;

        // PC root bridges publish three address cells, INTx, phandle and two APIC cells.
        if (length % 28 || (length && !data)) {
            valid = FALSE;
            break;
        }

        for (ULONG offset = 0; offset < length; offset += 28) {
            const UBYTE* parent = data + offset + 16;

            if (readCell(parent) != readCell(handle) || readCell(parent + 4) != pin) {
                continue;
            }

            struct InterruptRoute route;
            ULONG cells[] = {pin, readCell(parent + 8)};

            valid = !ResolveInterrupt(controller->ic_Key, cells, 2, &route) &&
                route.ir_Number == source && !(route.ir_Flags & INTF_EDGE);

            if (valid) {
                *flags = route.ir_Flags;
            }

            goto done;
        }
    }

done:
    DT_CloseKey(root);
    return valid;
}

LONG acquireHpetInterrupt(APTR DeviceTreeBase, struct Library* InterruptBase, struct Hpet* hpet,
    struct Interrupt* server, ULONG* comparator, ULONG* irq)
{
    if (!DeviceTreeBase || !InterruptBase || InterruptBase->lib_Version < 2) {
        return INTERR_NOT_READY;
    }

    if (!hpet || !server || !comparator || !irq) {
        return INTERR_BAD_ARGUMENT;
    }

    ULONG excluded;
    if (!excludedHpetRoutes(DeviceTreeBase, &excluded)) {
        return INTERR_NOT_READY;
    }

    for (unsigned timer = 0; timer < hpet->comparator_count; ++timer) {
        ULONG routes = hpetComparatorRoutes(hpet, timer) & ~excluded;

        for (unsigned gsi = 0; gsi < 32; ++gsi) {
            if (!(routes & (1UL << gsi))) {
                continue;
            }

            ULONG source = 32 + gsi; // Public PC shared-IRQ namespace: 32 + ACPI GSI.
            ULONG flags;

            if (!routeFlags(DeviceTreeBase, InterruptBase, source, &flags) ||
                AddInterruptServer(source, flags, server)) {
                continue;
            }

            // Preserve a peer's priority if this is already a shared line.
            ULONG servers;
            struct TagItem get[] = {{INTA_Servers, (ULONG)&servers}, {TAG_DONE, 0}};
            static const struct TagItem set[] = {{INTA_Priority, 16}, {TAG_DONE, 0}};

            if (GetInterruptAttrsA(source, get) == 1 &&
                (servers > 1 || SetInterruptAttrsA(source, set) == 1) &&
                !configureHpetComparator(hpet, timer, gsi)) {
                *comparator = timer;
                *irq = source;
                return 0;
            }

            if (RemInterruptServer(source, server)) {
                __builtin_trap();
            }
        }
    }

    return INTERR_NOT_READY;
}
