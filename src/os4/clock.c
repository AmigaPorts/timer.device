/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/clock.h"
#include "devicetree_address.h"

#include <exec/exec.h>
#include <interfaces/devicetree.h>
#include <interfaces/exec.h>
#include <interrupt/mmio.h>

static BOOL findClock(struct ExecIFace* exec, ULONG* address, ULONG* size)
{
    struct Library* resource = exec->OpenResource("devicetree.resource");
    if (!resource) {
        return FALSE;
    }

    struct DeviceTreeIFace* tree = (struct DeviceTreeIFace*)exec->GetInterface(resource, "main", 1, NULL);
    if (!tree) {
        return FALSE;
    }

    BOOL found = FALSE;
    APTR root = tree->DT_OpenKey("/");
    if (root) {
        APTR key = dtFindCompatible(tree, root, NULL, "intel,ce4100-hpet");
        found = key && dtGetRegister(tree, key, 0, address, size);
        tree->DT_CloseKey(root);
    }

    exec->DropInterface((struct Interface*)tree);
    return found;
}

static BOOL mapPage(struct TimerClock* clock, APTR page, unsigned index)
{
    struct MMUIFace* mmu = clock->mmu;
    const ULONG required = MEMATTRF_READ_WRITE | MEMATTRF_CACHEINHIBIT | MEMATTRF_GUARDED;
    const ULONG mask = MEMATTRF_NOT_MAPPED | MEMATTRF_RW_MASK | MEMATTRF_CACHEINHIBIT | MEMATTRF_GUARDED;
    ULONG attributes = mmu->GetMemoryAttrs(page, 0);
    BOOL borrowed = attributes != MEMATTRF_NOT_MAPPED;

    if (!borrowed) {
        if (!mmu->MapMemory(page, page, clock->page_size, required)) {
            return FALSE;
        }

        clock->owned[index] = page;
        attributes = mmu->GetMemoryAttrs(page, 0);
    }

    return (attributes & mask) == required && identityIoPage(clock->exec, mmu, page, borrowed);
}

void closeTimerClock(struct TimerClock* clock)
{
    if (!clock || !clock->mmu) {
        return;
    }

    for (unsigned i = 0; i < 2; ++i) {
        if (clock->owned[i]) {
            clock->mmu->UnmapMemory(clock->owned[i], clock->page_size);
        }
    }

    clock->exec->DropInterface((struct Interface*)clock->mmu);
    *clock = (struct TimerClock){0};
}

BOOL openTimerClock(struct TimerClock* clock, struct ExecBase* sys)
{
    if (!clock || clock->mmu || !sys || !sys->MainInterface) {
        return FALSE;
    }

    struct ExecIFace* exec = (struct ExecIFace*)sys->MainInterface;
    ULONG address, size;
    if (!findClock(exec, &address, &size) || (address & 1023) || size < 0x120) {
        return FALSE;
    }

    struct TimerClock pending = {.exec = exec};
    const struct TagItem tags[] = {
        { GCIT_CPUPageSize, (ULONG)&pending.page_size },
        { TAG_DONE, 0 }
    };

    exec->GetCPUInfo(tags);
    ULONG mask = pending.page_size - 1;
    if (pending.page_size < 4096 || (pending.page_size & mask) || !(address & ~mask)) {
        return FALSE;
    }

    pending.mmu = (struct MMUIFace*)exec->GetInterface(&sys->LibNode, "MMU", 1, NULL);
    if (!pending.mmu) {
        return FALSE;
    }

    // At most 32 comparators follow the 256-byte HPET register block.
    // A 1 KiB-aligned block may straddle a page boundary.
    ULONG first = address & ~mask;
    ULONG last = (address + (size < 0x500 ? size : 0x500) - 1) & ~mask;
    if (!mapPage(&pending, (APTR)first, 0) || (first != last && !mapPage(&pending, (APTR)last, 1)) ||
        openHpet((APTR)address, size, &pending.hpet)) {
        closeTimerClock(&pending);
        return FALSE;
    }

    uint64_t frequency = UINT64_C(1000000000000000) / pending.hpet.period;
    if (frequency > UINT32_MAX) {
        closeTimerClock(&pending);
        return FALSE;
    }

    pending.frequency = frequency;
    *clock = pending;
    return TRUE;
}
