/* SPDX-License-Identifier: MPL-2.0 */
// Read the comparator configuration of every published HPET. No interrupt
// ownership, timer programming or access to the message address registers.
#include <proto/exec.h>
#include <stdio.h>
#define __NOLIBBASE__
#include <proto/devicetree.h>
#include "devicetree_address.h"
#include "hpet_registers.h"

int main(void)
{
    APTR DeviceTreeBase = OpenResource((CONST_STRPTR)"devicetree.resource");
    if (!DeviceTreeBase) {
        return 20;
    }

    APTR root = DT_OpenKey((CONST_STRPTR)"/");
    if (!root) {
        return 20;
    }

    APTR key = NULL;
    int status = 20;
    while ((key = dtFindCompatible(DeviceTreeBase, root, key, "intel,ce4100-hpet"))) {
        ULONG address, size;
        struct Hpet hpet;
        struct HpetMessages messages;

        if (!dtGetRegister(DeviceTreeBase, key, 0, &address, &size) ||
            openHpet((volatile void*)address, size, &hpet) || readHpetMessages(&hpet, &messages)) {
            status = 20;
            break;
        }

        printf("HPET %08lx timers=%u FSB capable=%08lx selected=%08lx armed=%08lx\n",
            (unsigned long)address, hpet.comparator_count, (unsigned long)messages.capable,
            (unsigned long)messages.selected, (unsigned long)messages.armed);
        status = 0;
    }

    DT_CloseKey(root);
    return status;
}
