/* SPDX-License-Identifier: MPL-2.0 */
// Independent native PC implementation of the Amiga timer.device public ABI.
#include <stdint.h>
#include <stddef.h>
#include <exec/execbase.h>
#include <exec/interrupts.h>
#include <exec/resident.h>
#include <exec/errors.h>
#include <devices/timer.h>
#include <devices/newstyle.h>
#include <hardware/intbits.h>
#define __NOLIBBASE__
#define EXEC_BASE_NAME (*(struct ExecBase**)4UL)
#include <proto/exec.h>
#include <proto/interrupt.h>
#include <proto/devicetree.h>
#include "devicetree_address.h"
#include "hpet.h"
#include "hpet_interrupt.h"
#include "time_math.h"

LONG __attribute__((used, section(".text.entry"))) doNotExecute(void)
{
    return -1;
}

extern const UBYTE rom_end;

struct PcTimerBase {
    struct Device device;
    struct Node init_node;
    struct Library* interrupt_library;
    APTR previous_cold_reboot;
    struct Hpet hpet;
    struct Unit units[5];
    struct Interrupt timer, frame;
    uint64_t last_count, uptime, next_frame;
    struct timeval system_time, last_return;
    ULONG period, frequency, fraction, irq, comparator;
    UBYTE returned_time;
    UBYTE frame_enabled;
    UBYTE resetting;
    UBYTE stopped;
    UBYTE overdue;
};

static APTR deviceInit(ULONG seglist asm("a0"), struct ExecBase* exec_base asm("a6"));

static const char init_name[] = "PC timer.device initialization";
static const char device_name[] = LIBRARY_NAME;
static const char device_id[] = VERSION_STRING;

const struct Resident timerResident
    __attribute__((used)) = {RTC_MATCHWORD, (struct Resident*)&timerResident, (APTR)&rom_end, RTF_COLDSTART,
        LIBRARY_VERSION, NT_DEVICE, 66, (APTR)device_name, (APTR)device_id, (APTR)deviceInit};

static BOOL openClock(APTR DeviceTreeBase, struct Hpet* hpet)
{
    if (!DeviceTreeBase) {
        return FALSE;
    }

    APTR root = DT_OpenKey((CONST_STRPTR) "/");

    if (!root) {
        return FALSE;
    }

    APTR key = dtFindCompatible(DeviceTreeBase, root, NULL, "intel,ce4100-hpet");
    ULONG address, size;
    BOOL ready =
        key && dtGetRegister(DeviceTreeBase, key, 0, &address, &size) && !openHpet((volatile void*)address, size, hpet);

    DT_CloseKey(root);
    return ready;
}

// Invoke Exec's installed chain at the native HPET callback level. Exec owns
// ordering and claims; this does not duplicate its server-list dispatcher.
static void dispatchFrame(void)
{
    struct ExecBase* exec_base = EXEC_BASE_NAME;
    struct IntVector* vector = &exec_base->IntVects[INTB_VERTB];

    // A0 retains the Amiga server ABI value only; no custom register is accessed.
    register APTR custom asm("a0") = (APTR)0xdff000;
    register ULONG sources asm("d1") = INTF_VERTB;
    register APTR data asm("a1") = vector->iv_Data;
    register APTR code asm("a5") = vector->iv_Code;
    register struct ExecBase* sys_base asm("a6") = exec_base;

    __asm__ volatile("jsr (a5)"
                     : "+r"(custom), "+r"(sources), "+r"(data), "+r"(code), "+r"(sys_base)
                     :
                     : "d0", "cc", "memory");
}

static uint64_t timeValue(const struct timeval* time)
{
    return ((uint64_t)time->tv_secs << 32) | time->tv_micro;
}

static void setValue(struct timeval* time, uint64_t value)
{
    time->tv_secs = value >> 32;
    time->tv_micro = value;
}

static void addMicros(struct timeval* time, uint64_t micros)
{
    ULONG rest;

    time->tv_secs += timerDivide64(micros, 1000000, &rest);
    rest += time->tv_micro;

    if (rest >= 1000000) {
        rest -= 1000000;
        ++time->tv_secs;
    }

    time->tv_micro = rest;
}

static uint64_t updateTime(struct PcTimerBase* base)
{
    uint64_t now = readHpetCount(&base->hpet);
    uint64_t micros = timerElapsedMicros(now - base->last_count, base->period, &base->fraction);
    base->last_count = now;
    base->uptime += micros;
    addMicros(&base->system_time, micros);
    return now;
}

static void nextFrame(struct PcTimerBase* base)
{
    struct ExecBase* SysBase = *(struct ExecBase**)4;
    ULONG rate = SysBase->VBlankFrequency, rest;

    if (!base->frame_enabled && rate) {
        SysBase->PowerSupplyFrequency = rate;
    }

    base->frame_enabled = rate != 0;

    if (!rate) {
        return;
    }

    uint64_t seconds = timerDivide64(base->uptime, 1000000, &rest);
    ULONG ordinal = rest * rate / 1000000 + 1;
    base->next_frame = timerMultiply64(seconds, 1000000) + (ordinal * 1000000 + rate - 1) / rate;
}

static struct List* queue(struct PcTimerBase* base, unsigned unit)
{
    return &base->units[unit].unit_MsgPort.mp_MsgList;
}

static void finish(struct timerequest* request, BYTE error)
{
    Remove(&request->tr_node.io_Message.mn_Node);
    request->tr_time.tv_secs = request->tr_time.tv_micro = 0;
    request->tr_node.io_Error = error;
    ReplyMsg(&request->tr_node.io_Message);
}

static void expire(struct PcTimerBase* base, unsigned unit, uint64_t now)
{
    struct List* list = queue(base, unit);

    for (;;) {
        struct timerequest* request = (void*)list->lh_Head;

        if (!request->tr_node.io_Message.mn_Node.ln_Succ || timeValue(&request->tr_time) > now) {
            break;
        }

        finish(request, 0);
    }
}

static void schedule(struct PcTimerBase* base, uint64_t now)
{
    if (base->resetting || base->stopped) {
        return;
    }

    // HPET timekeeping is available before graphics selects a display cadence.
    // Opening the clock or submitting work after that selection starts frames;
    // no invented rate or periodic polling interrupt is needed before it.
    if (!base->frame_enabled) {
        nextFrame(base);
    }

    BOOL pending = base->frame_enabled;
    uint64_t deadline = 0;

    if (pending) {
        uint64_t delay = base->next_frame > base->uptime ? base->next_frame - base->uptime : 0;
        deadline = now + timerIntervalTicks(delay, base->period);
    }

    static const UBYTE units[] = {UNIT_MICROHZ, UNIT_ECLOCK, UNIT_WAITECLOCK};

    for (unsigned i = 0; i < sizeof(units) / sizeof(units[0]); ++i) {
        struct timerequest* head = (void*)queue(base, units[i])->lh_Head;

        if (head->tr_node.io_Message.mn_Node.ln_Succ) {
            uint64_t when = timeValue(&head->tr_time);

            if (when < now) {
                when = now;
            }

            if (!pending || when < deadline) {
                deadline = when;
            }

            pending = TRUE;
        }
    }

    base->overdue = FALSE;

    if (!pending) {
        if (stopHpetComparator(&base->hpet, base->comparator)) {
            __builtin_trap();
        }

        return;
    }

    struct Library* InterruptBase = base->interrupt_library;
    LONG result = armHpetComparator(&base->hpet, base->comparator, deadline);

    if (result < 0) {
        __builtin_trap();
    }

    if (result) {
        // The deadline passed during programming. No HPET status bit will be set.
        static const struct TagItem tags[] = {{INTA_Pending, TRUE}, {TAG_DONE, 0}};
        base->overdue = TRUE;

        if (SetInterruptAttrsA(base->irq, tags) != 1) {
            __builtin_trap();
        }
    }
}

// All timer units share one comparator. Keep the free-running clock and
// absolute deadlines intact so overdue requests fire on restart.
static BYTE setStopped(struct PcTimerBase* base, BOOL stopped, uint64_t now)
{
    if (base->resetting) {
        return IOERR_ABORTED;
    }

    if (base->stopped == stopped) {
        return 0;
    }

    if (stopped) {
        // Stop only this comparator. A PCI peer may still need the line.
        if (stopHpetComparator(&base->hpet, base->comparator)) {
            schedule(base, now);
            return IOERR_ABORTED;
        }

        base->overdue = FALSE;
        base->stopped = TRUE;
    } else {
        base->stopped = FALSE;
        schedule(base, now);
    }

    return 0;
}

static ULONG timerCallback(ULONG irq asm("d0"), struct PcTimerBase* base asm("a1"), struct ExecBase* exec_base asm("a6"))
{
    (void)exec_base;

    if (irq != base->irq) {
        __builtin_trap();
    }

    Disable();

    if (base->stopped || base->resetting ||
        (!base->overdue && !hpetComparatorPending(&base->hpet, base->comparator))) {
        Enable();
        return 0;
    }

    if (stopHpetComparator(&base->hpet, base->comparator)) {
        __builtin_trap();
    }

    uint64_t now = updateTime(base);
    expire(base, UNIT_MICROHZ, now);
    expire(base, UNIT_ECLOCK, now);
    expire(base, UNIT_WAITECLOCK, now);

    BOOL frame_due = base->frame_enabled && base->uptime >= base->next_frame;

    if (frame_due) {
        nextFrame(base);
    }

    schedule(base, now);
    Enable();

    if (frame_due) {
        dispatchFrame();
    }

    return 1;
}

static ULONG frameCallback(struct PcTimerBase* base asm("a1"))
{
    struct ExecBase* SysBase = *(struct ExecBase**)4;
    Disable();
    // Preserve the original timer's quantum accounting and Exec reschedule flags.
    if (!--SysBase->Elapsed) {
        SysBase->Elapsed = SysBase->Quantum;
        SysBase->SysFlags |= 0xc000;
    }

    uint64_t now = updateTime(base);
    expire(base, UNIT_VBLANK, now);
    expire(base, UNIT_WAITUNTIL, timeValue(&base->system_time));
    Enable();
    return 0;
}

static LONG deviceOpen(struct timerequest* request asm("a1"), ULONG unit asm("d0"), ULONG flags asm("d1"),
    struct PcTimerBase* base asm("a6"))
{
    (void)flags;

    if (unit >= 5) {
        request->tr_node.io_Device = (void*)-1;
        request->tr_node.io_Unit = (void*)-1;
        request->tr_node.io_Error = IOERR_OPENFAIL;
        return IOERR_OPENFAIL;
    }

    ++base->device.dd_Library.lib_OpenCnt;
    ++base->units[unit].unit_OpenCnt;
    request->tr_node.io_Device = &base->device;
    request->tr_node.io_Unit = &base->units[unit];
    request->tr_node.io_Error = 0;

    Disable();

    if (!base->frame_enabled) {
        schedule(base, updateTime(base));
    }

    Enable();
    return 0;
}

static ULONG deviceClose(struct timerequest* request asm("a1"), struct PcTimerBase* base asm("a6"))
{
    --base->device.dd_Library.lib_OpenCnt;
    --request->tr_node.io_Unit->unit_OpenCnt;
    request->tr_node.io_Device = (void*)-1;
    request->tr_node.io_Unit = (void*)-1;
    return 0;
}

// Like the ROM timer, this kernel service and its interrupt dependency persist.
static ULONG deviceExpunge(void)
{
    return 0;
}

static ULONG deviceReserved(void)
{
    return 0;
}

void pcTimerAddTime(struct timeval* dest, const struct timeval* source)
{
    ULONG seconds = dest->tv_secs + source->tv_secs;
    ULONG micros = dest->tv_micro + source->tv_micro;

    while ((LONG)micros >= 1000000) {
        micros -= 1000000;
        ++seconds;
    }

    dest->tv_secs = seconds;
    dest->tv_micro = micros;
}

void pcTimerSubTime(struct timeval* dest, const struct timeval* source)
{
    ULONG seconds = dest->tv_secs - source->tv_secs;
    ULONG micros = dest->tv_micro - source->tv_micro;

    while ((LONG)micros < 0) {
        micros += 1000000;
        --seconds;
    }

    dest->tv_secs = seconds;
    dest->tv_micro = micros;
}

LONG pcTimerCmpTime(const struct timeval* dest, const struct timeval* source)
{
    uint64_t left = timeValue(dest), right = timeValue(source);
    return left == right ? 0 : (left > right ? -1 : 1);
}

ULONG pcTimerReadEClock(struct EClockVal* dest asm("a0"), struct PcTimerBase* base asm("a6"))
{
    Disable();

    uint64_t now = readHpetCountFromHigh(&base->hpet, base->last_count >> 32);
    dest->ev_hi = now >> 32;
    dest->ev_lo = now;
    Enable();
    return base->frequency;
}

void pcTimerGetSysTime(struct timeval* dest asm("a0"), struct PcTimerBase* base asm("a6"))
{
    Disable();
    updateTime(base);

    struct timeval value = base->system_time;

    if (base->returned_time && timeValue(&value) <= timeValue(&base->last_return)) {
        value = base->last_return;
        addMicros(&value, 1);
    }

    base->last_return = value;
    base->returned_time = 1;
    *dest = value;
    Enable();
}

// The timer's direct-call ABI explicitly preserves the argument address registers.
extern void timerAddTime(void), timerSubTime(void), timerCmpTime(void), timerReadEClock(void), timerGetSysTime(void);
__asm__(".globl _timerAddTime,_timerSubTime,_timerCmpTime,_timerReadEClock,_timerGetSysTime\n"
        "_timerAddTime:\n movem.l a0-a1,-(sp)\n move.l a1,-(sp)\n move.l a0,-(sp)\n"
        "jsr _pcTimerAddTime\n addq.l #8,sp\n movem.l (sp)+,a0-a1\n rts\n"
        "_timerSubTime:\n movem.l a0-a1,-(sp)\n move.l a1,-(sp)\n move.l a0,-(sp)\n"
        "jsr _pcTimerSubTime\n addq.l #8,sp\n movem.l (sp)+,a0-a1\n rts\n"
        "_timerCmpTime:\n movem.l a0-a1,-(sp)\n move.l a1,-(sp)\n move.l a0,-(sp)\n"
        "jsr _pcTimerCmpTime\n addq.l #8,sp\n movem.l (sp)+,a0-a1\n rts\n"
        "_timerReadEClock:\n move.l a0,-(sp)\n jsr _pcTimerReadEClock\n move.l (sp)+,a0\n rts\n"
        "_timerGetSysTime:\n move.l a0,-(sp)\n jsr _pcTimerGetSysTime\n move.l (sp)+,a0\n rts\n");

static LONG abortRequest(struct timerequest* request asm("a1"), struct PcTimerBase* base asm("a6"))
{
    Disable();

    LONG result = -1;

    for (unsigned unit = 0; unit < 5; ++unit) {
        struct Node* node = queue(base, unit)->lh_Head;

        while (node->ln_Succ) {
            if (node == &request->tr_node.io_Message.mn_Node) {
                finish(request, IOERR_ABORTED);
                schedule(base, updateTime(base));
                result = 0;
                goto done;
            }

            node = node->ln_Succ;
        }
    }

done:
    Enable();
    return result;
}

static const UWORD supported_commands[] = {
    NSCMD_DEVICEQUERY, TR_ADDREQUEST, TR_GETSYSTIME, TR_SETSYSTIME, CMD_STOP, CMD_START, 0};

static void beginIO(struct timerequest* request asm("a1"), struct PcTimerBase* base asm("a6"))
{
    Disable();
    request->tr_node.io_Error = 0;

    if (request->tr_node.io_Message.mn_Node.ln_Type == NT_MESSAGE && !abortRequest(request, base)) {
        Enable();
        return;
    }

    request->tr_node.io_Message.mn_Node.ln_Type = NT_MESSAGE;

    uint64_t now = updateTime(base);
    unsigned unit;

    for (unit = 0; unit < 5 && request->tr_node.io_Unit != &base->units[unit]; ++unit) {
    }

    if (unit == 5) {
        request->tr_node.io_Error = IOERR_OPENFAIL;
    } else if (request->tr_node.io_Command == CMD_STOP || request->tr_node.io_Command == CMD_START) {
        request->tr_node.io_Error = setStopped(base, request->tr_node.io_Command == CMD_STOP, now);
    } else if (request->tr_node.io_Command == TR_GETSYSTIME) {
        pcTimerGetSysTime(&request->tr_time, base);
    } else if (request->tr_node.io_Command == TR_SETSYSTIME) {
        base->system_time.tv_secs = request->tr_time.tv_secs;
        base->system_time.tv_micro = 0;
        addMicros(&base->system_time, request->tr_time.tv_micro);
        base->fraction = 0;
        base->returned_time = 0;
        request->tr_time.tv_secs = request->tr_time.tv_micro = 0;
    } else if (request->tr_node.io_Command == NSCMD_DEVICEQUERY) {
        struct IOStdReq* io = (void*)request;

        if (io->io_Length < sizeof(struct NSDeviceQueryResult)) {
            io->io_Error = IOERR_BADLENGTH;
        } else {
            struct NSDeviceQueryResult* result = io->io_Data;
            result->nsdqr_DevQueryFormat = 0;
            result->nsdqr_SizeAvailable = sizeof(*result);
            result->nsdqr_DeviceType = NSDEVTYPE_TIMER;
            result->nsdqr_DeviceSubType = 0;
            result->nsdqr_SupportedCommands = (APTR)supported_commands;
            io->io_Actual = sizeof(*result);
        }
    } else if (request->tr_node.io_Command == TR_ADDREQUEST) {
        uint64_t target = timeValue(&request->tr_time);

        if (unit == UNIT_MICROHZ || unit == UNIT_VBLANK) {
            uint64_t micros = timerMultiply32(request->tr_time.tv_secs, 1000000) + request->tr_time.tv_micro;
            target = now + timerIntervalTicks(micros, base->period);
        } else if (unit == UNIT_ECLOCK) {
            target += now;
        }

        setValue(&request->tr_time, target);
        request->tr_node.io_Flags &= ~IOF_QUICK;

        struct List* list = queue(base, unit);
        struct Node* previous = (struct Node*)&list->lh_Head;
        struct Node* node = previous->ln_Succ;

        while (node->ln_Succ && timeValue(&((struct timerequest*)node)->tr_time) <= target) {
            previous = node;
            node = node->ln_Succ;
        }

        Insert(list, &request->tr_node.io_Message.mn_Node, previous);
        schedule(base, now);
        Enable();
        return;
    } else {
        request->tr_node.io_Error = IOERR_NOCMD;
        request->tr_time.tv_secs = request->tr_time.tv_micro = 0;
    }

    if (!(request->tr_node.io_Flags & IOF_QUICK)) {
        ReplyMsg(&request->tr_node.io_Message);
    }

    Enable();
}

static const APTR function_table[] = {(APTR)deviceOpen, (APTR)deviceClose, (APTR)deviceExpunge, (APTR)deviceReserved,
    (APTR)beginIO, (APTR)abortRequest, (APTR)timerAddTime, (APTR)timerSubTime, (APTR)timerCmpTime,
    (APTR)timerReadEClock, (APTR)timerGetSysTime, (APTR)-1};

static void coldReboot(struct ExecBase* exec_base asm("a6"))
{
    struct Node* initialized = OpenResource(init_name);
    struct PcTimerBase* base = (void*)((UBYTE*)initialized - offsetof(struct PcTimerBase, init_node));
    struct Library* InterruptBase = base->interrupt_library;

    Disable();
    base->resetting = TRUE;
    stopHpetComparator(&base->hpet, base->comparator);

    // ColdReboot may run outside task context. Avoid taking the library's
    // server semaphore and leave any other devices on this line running.
    ULONG servers;
    struct TagItem get[] = {{INTA_Servers, (ULONG)&servers}, {TAG_DONE, 0}};

    if (GetInterruptAttrsA(base->irq, get) == 1 && servers == 1) {
        DisableInterrupt(base->irq);
    }

    Enable();

    register struct ExecBase* sys asm("a6") = exec_base;
    register APTR previous asm("a0") = base->previous_cold_reboot;
    __asm__ volatile("jsr (a0)" : "+r"(sys), "+r"(previous) : : "d0", "d1", "a1", "cc", "memory");
}

static APTR deviceInit(ULONG seglist asm("a0"), struct ExecBase* exec_base asm("a6"))
{
    (void)seglist;
    Forbid();

    struct PcTimerBase* base = NULL;
    struct Node* initialized = OpenResource(init_name);

    if (initialized) {
        base = (void*)((UBYTE*)initialized - offsetof(struct PcTimerBase, init_node));
        goto done;
    }

    if (FindName(&exec_base->DeviceList, device_name)) {
        goto done;
    }

    struct Library* InterruptBase = OpenLibrary("interrupt.library", 2);

    if (!InterruptBase) {
        goto done;
    }

    struct Hpet hpet;

    if (!openClock(OpenResource("devicetree.resource"), &hpet)) {
        goto failed;
    }

    ULONG period = hpet.period;
    uint64_t frequency = period ? timerDivide64(UINT64_C(1000000000000000), period, 0) : 0;

    if (!frequency || frequency > UINT32_MAX) {
        goto failed;
    }

    base = (void*)MakeLibrary((APTR)function_table, NULL, NULL, sizeof(*base), 0);

    if (!base) {
        goto failed;
    }

    base->device.dd_Library.lib_Node.ln_Type = NT_DEVICE;
    base->device.dd_Library.lib_Node.ln_Name = (char*)device_name;
    base->device.dd_Library.lib_Flags = LIBF_SUMUSED | LIBF_CHANGED;
    base->device.dd_Library.lib_Version = LIBRARY_VERSION;
    base->device.dd_Library.lib_Revision = LIBRARY_REVISION;
    base->device.dd_Library.lib_IdString = (STRPTR)device_id;

    base->interrupt_library = InterruptBase;
    base->hpet = hpet;
    base->period = period;
    base->frequency = frequency;

    for (unsigned unit = 0; unit < 5; ++unit) {
        struct List* list = queue(base, unit);
        list->lh_Head = (struct Node*)&list->lh_Tail;
        list->lh_Tail = NULL;
        list->lh_TailPred = (struct Node*)&list->lh_Head;
    }

    struct Library* clock = OpenResource("battclock.resource");

    if (clock) {
        register struct Library* clock_base asm("a6") = clock;
        register ULONG seconds asm("d0");
        __asm__ volatile("jsr -12(a6)" : "=r"(seconds), "+r"(clock_base) : : "d1", "a0", "a1", "cc", "memory");
        base->system_time.tv_secs = seconds;
    }

    base->timer.is_Node.ln_Type = base->frame.is_Node.ln_Type = NT_INTERRUPT;
    base->timer.is_Node.ln_Name = base->frame.is_Node.ln_Name = (char*)device_name;
    base->timer.is_Data = base->frame.is_Data = base;
    base->timer.is_Code = (APTR)timerCallback;
    base->frame.is_Code = (APTR)frameCallback;
    base->frame.is_Node.ln_Pri = 2;

    Disable();

    if (acquireHpetInterrupt(OpenResource("devicetree.resource"), InterruptBase, &base->hpet, &base->timer,
            &base->comparator, &base->irq)) {
        Enable();
        goto failed;
    }

    base->last_count = readHpetCount(&base->hpet);
    nextFrame(base);
    AddIntServer(5, &base->frame);
    exec_base->ex_EClockFrequency = base->frequency;
    exec_base->PowerSupplyFrequency = exec_base->VBlankFrequency;

    AddDevice(&base->device);
    base->init_node.ln_Type = NT_RESOURCE;
    base->init_node.ln_Name = (char*)init_name;
    AddResource(&base->init_node);
    // ColdReboot has no device-base argument. The lifetime of the initialization
    // resource is the same as that of this non-expunging timer.device.
    base->previous_cold_reboot = SetFunction(&exec_base->LibNode, -726, (APTR)coldReboot);

    schedule(base, base->last_count);
    Enable();
    goto done;

failed:
    if (base) {
        ULONG negative = base->device.dd_Library.lib_NegSize;
        FreeMem((UBYTE*)base - negative, negative + base->device.dd_Library.lib_PosSize);
        base = NULL;
    }

    CloseLibrary(InterruptBase);

done:
    Permit();
    return base;
}
