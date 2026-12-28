/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/clock.h"
#include <exec/exec.h>
#include <interfaces/devicetree.h>
#include <interfaces/exec.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { abort(); } } while (0)

enum { PAGE = 4096 };
static uint32_t* memory;
static ULONG reg[3];
static char compatible[] = "intel,ce4100-hpet";
static struct ExecBase sys;
static struct Library resource;
static struct DeviceTreeIFace tree;
static struct MMUIFace mmu;
static unsigned interfaces, keys, owned, borrowed, rejected, redirected;
static const ULONG required = MEMATTRF_READ_WRITE | MEMATTRF_GUARDED | MEMATTRF_CACHEINHIBIT;
static ULONG borrowed_attrs;

static APTR openResource(struct ExecIFace* self, CONST_STRPTR name)
{
    CHECK(self && !strcmp(name, "devicetree.resource"));
    return &resource;
}

static struct Interface* obtain(struct ExecIFace* self, struct Library* base, CONST_STRPTR name,
    ULONG version, const struct TagItem* tags)
{
    CHECK(self && version == 1 && !tags);
    ++interfaces;
    if (base == &resource) {
        CHECK(!strcmp(name, "main"));
        return (struct Interface*)&tree;
    }

    CHECK(base == &sys.LibNode && !strcmp(name, "MMU"));
    return (struct Interface*)&mmu;
}

static void drop(struct ExecIFace* self, struct Interface* iface)
{
    CHECK(self && iface && interfaces && !keys && !owned);
    --interfaces;
}

static APTR openKey(struct DeviceTreeIFace* self, CONST_STRPTR name)
{
    CHECK(self == &tree && !strcmp(name, "/"));
    ++keys;
    return &tree;
}

static void closeKey(struct DeviceTreeIFace* self, APTR key)
{
    CHECK(self == &tree && key == &tree && keys);
    --keys;
}

static APTR findProperty(struct DeviceTreeIFace* self, APTR key, CONST_STRPTR name)
{
    CHECK(self == &tree && (key == &tree || key == reg));
    if (key == reg && !strcmp(name, "compatible")) {
        return compatible;
    }

    return key == reg && !strcmp(name, "reg") ? reg : NULL;
}

static ULONG length(struct DeviceTreeIFace* self, APTR property)
{
    CHECK(self == &tree && (property == compatible || property == reg));
    return property == compatible ? sizeof(compatible) : sizeof(reg);
}

static CONST_APTR value(struct DeviceTreeIFace* self, APTR property)
{
    CHECK(self == &tree);
    return property;
}

static APTR child(struct DeviceTreeIFace* self, APTR key, APTR previous)
{
    CHECK(self == &tree);
    return key == &tree && !previous ? reg : NULL;
}

static APTR parent(struct DeviceTreeIFace* self, APTR key)
{
    CHECK(self == &tree);
    return key == reg ? &tree : NULL;
}

static void cpuInfo(struct ExecIFace* self, const struct TagItem* tags)
{
    CHECK(self && tags[0].ti_Tag == GCIT_CPUPageSize);
    *(ULONG*)tags[0].ti_Data = PAGE;
}

static unsigned bit(APTR ptr)
{
    ULONG offset = (ULONG)ptr - (ULONG)memory;
    CHECK(offset < 2 * PAGE && !(offset % PAGE));
    return 1U << (offset / PAGE);
}

static ULONG attributes(struct MMUIFace* self, APTR ptr, ULONG flags)
{
    CHECK(self == &mmu && !flags);
    if (borrowed & bit(ptr)) {
        return borrowed_attrs;
    }

    return (owned & bit(ptr)) ? required : MEMATTRF_NOT_MAPPED;
}

static BOOL map(struct MMUIFace* self, APTR ptr, APTR target, ULONG size, ULONG flags)
{
    CHECK(self == &mmu && ptr == target && size == PAGE && flags == required);
    CHECK(!((borrowed | owned) & bit(ptr)));
    if (bit(ptr) & rejected) {
        return FALSE;
    }

    owned |= bit(ptr);
    return TRUE;
}

static void unmap(struct MMUIFace* self, APTR ptr, ULONG size)
{
    CHECK(self == &mmu && size == PAGE && (owned & bit(ptr)));
    owned &= ~bit(ptr);
}

static APTR supervisor(struct ExecIFace* self)
{
    CHECK(self);
    return NULL;
}

static APTR physical(struct MMUIFace* self, APTR ptr)
{
    CHECK(self == &mmu && ((borrowed | owned) & bit(ptr)));
    return (redirected & bit(ptr)) ? (APTR)((ULONG)ptr + PAGE) : ptr;
}

int main(void)
{
    // AmigaOS 4 can relocate static data to an address between page boundaries.
    static uint32_t storage[3 * PAGE / sizeof(uint32_t)];
    memory = (uint32_t*)(((uintptr_t)storage + PAGE - 1) & ~(uintptr_t)(PAGE - 1));

    static struct ExecIFace exec = {
        .OpenResource = openResource, .GetInterface = obtain, .DropInterface = drop,
        .GetCPUInfo = cpuInfo, .SuperState = supervisor
    };
    sys.MainInterface = (struct Interface*)&exec;
    tree.DT_OpenKey = openKey;
    tree.DT_CloseKey = closeKey;
    tree.DT_GetChild = child;
    tree.DT_GetParent = parent;
    tree.DT_FindProperty = findProperty;
    tree.DT_GetPropLen = length;
    tree.DT_GetPropValue = value;
    mmu.GetMemoryAttrs = attributes;
    mmu.GetPhysicalAddress = physical;
    mmu.MapMemory = map;
    mmu.UnmapMemory = unmap;

    struct TimerClock clock = {0};
    uint32_t* registers = memory + (PAGE - 1024) / 4;
    reg[1] = (ULONG)registers;
    reg[2] = 0x500;
    registers[0] = __builtin_bswap32(0x3f01);
    registers[1] = __builtin_bswap32(10000000);
    registers[4] = __builtin_bswap32(1);

    borrowed_attrs = required;
    for (borrowed = 0; borrowed < 4; ++borrowed) {
        CHECK(openTimerClock(&clock, &sys));
        CHECK(clock.frequency == 100000000 && clock.hpet.registers == registers);
        CHECK(owned == (3 ^ borrowed) && !keys && interfaces == 1);
        CHECK(!openTimerClock(&clock, &sys));
        closeTimerClock(&clock);
        closeTimerClock(&clock);
        CHECK(!interfaces && !keys && !owned);
    }

    // The second page belongs to another device. Neither an unguarded page
    // nor a mapping to a different physical page is safe for register I/O.
    borrowed = 2;
    borrowed_attrs = required & ~MEMATTRF_GUARDED;
    CHECK(!openTimerClock(&clock, &sys));
    CHECK(!interfaces && !keys && !owned);
    borrowed_attrs = required;
    redirected = 2;
    CHECK(!openTimerClock(&clock, &sys));
    CHECK(!interfaces && !keys && !owned);

    redirected = 0;
    borrowed = 0;
    rejected = 2;
    CHECK(!openTimerClock(&clock, &sys));
    CHECK(!interfaces && !keys && !owned);
    rejected = 0;
    registers[1] = __builtin_bswap32(1);
    CHECK(!openTimerClock(&clock, &sys));
    CHECK(!interfaces && !keys && !owned);
    registers[1] = __builtin_bswap32(10000000);
    registers[4] = 0;
    CHECK(!openTimerClock(&clock, &sys));
    CHECK(!interfaces && !keys && !owned);

    registers[4] = __builtin_bswap32(1);
    reg[0] = 1;
    CHECK(!openTimerClock(&clock, &sys));
    CHECK(!interfaces && !keys && !owned);
    return 0;
}
