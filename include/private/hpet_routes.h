/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#ifdef __amigaos4__
#include <inline4/devicetree.h>
#else
#include <proto/devicetree.h>
#endif

static ULONG readCell(const UBYTE* value)
{
    return ((ULONG)value[0] << 24) | ((ULONG)value[1] << 16) | ((ULONG)value[2] << 8) | value[3];
}

// ISA source overrides can put legacy devices on non-legacy GSIs.
static inline BOOL excludedHpetRoutes(APTR DeviceTreeBase, ULONG* mask)
{
#ifdef __amigaos4__
    struct DeviceTreeIFace* IDeviceTree = DeviceTreeBase;
#endif
    APTR platform = DT_OpenKey((CONST_STRPTR) "/emu68");

    if (!platform) {
        return FALSE;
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
        return FALSE;
    }

    *mask = excluded;
    return TRUE;
}
