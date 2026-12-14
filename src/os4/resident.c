/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/interface.h"

#include <dos/dos.h>
#include <exec/exec.h>
#include <interfaces/exec.h>

static const char name[] = "hpet.timer";
static const char id[] = VERSION_STRING;

static uint64_t counter(const struct EClockVal* value)
{
    return ((uint64_t)value->ev_hi << 32) | value->ev_lo;
}

static BOOL startSchedule(struct TimerDevice* base, struct TimerIFace* original)
{
    struct TimerClock* clock = &base->clock;
    struct EClockVal first, last;
    struct TimeVal epoch;

    // The raw E-clock must advance in HPET ticks. Bracket each sample so
    // neither the read latency nor the counters' initial offsets matter.
    uint64_t before = readHpetCount(&clock->hpet);
    ULONG rate = original->ReadEClock(&first);
    uint64_t after = readHpetCount(&clock->hpet);
    original->GetSysTime(&epoch);
    uint64_t next = readHpetCount(&clock->hpet);
    original->ReadEClock(&last);
    uint64_t end = readHpetCount(&clock->hpet);

    uint64_t elapsed = counter(&last) - counter(&first);
    if (!rate || rate == clock->frequency || next == after || elapsed < next - after || elapsed > end - before) {
        return FALSE;
    }

    initTimerSchedule(&base->schedule, clock->exec, clock->hpet.period, next, &epoch);
    base->alarm.clock = clock;
    base->alarm.schedule = &base->schedule;
    base->alarm.configured = TRUE;
    return TRUE;
}

static BOOL openWake(struct TimerDevice* base)
{
    struct TimerWake* wake = &base->wake;
    struct ExecIFace* exec = base->clock.exec;
    const struct TagItem interruptTags[] = {
        { ASOINTR_SoftInt, TRUE },
        { ASOINTR_Name, (ULONG)name },
        { ASOINTR_Code, (ULONG)wakeTimer },
        { ASOINTR_Data, (ULONG)base },
        { TAG_DONE, 0 }
    };
    wake->interrupt = exec->AllocSysObject(ASOT_INTERRUPT, interruptTags);
    if (!wake->interrupt) {
        return FALSE;
    }

    const struct TagItem portTags[] = {
        { ASOPORT_Action, PA_SOFTINT },
        { ASOPORT_AllocSig, FALSE },
        { ASOPORT_Target, (ULONG)wake->interrupt },
        { TAG_DONE, 0 }
    };
    wake->replies = exec->AllocSysObject(ASOT_PORT, portTags);
    if (!wake->replies) {
        return FALSE;
    }

    const struct TagItem ioTags[] = {
        { ASOIOR_Size, sizeof(*wake->request) },
        { ASOIOR_ReplyPort, (ULONG)wake->replies },
        { TAG_DONE, 0 }
    };
    wake->request = exec->AllocSysObject(ASOT_IOREQUEST, ioTags);
    if (!wake->request || exec->OpenDevice(TIMERNAME, UNIT_ECLOCK, &wake->request->Request, 0)) {
        return FALSE;
    }

    struct Library* system = &wake->request->Request.io_Device->dd_Library;
    wake->provider = (APTR)exec->GetInterface(system, "__device", 1, NULL);
    struct TimerIFace* original = (APTR)exec->GetInterface(system, "main", 1, NULL);
    BOOL ready = wake->provider && original && system->lib_Node.ln_Pri < 127 && startSchedule(base, original);
    if (original) {
        exec->DropInterface((struct Interface*)original);
    }

    if (!ready) {
        if (wake->provider) {
            exec->DropInterface((struct Interface*)wake->provider);
        }
        exec->CloseDevice(&wake->request->Request);
        return FALSE;
    }

    base->device.dd_Library.lib_Node.ln_Pri = system->lib_Node.ln_Pri + 1;
    return TRUE;
}

static APTR init(APTR unused, BPTR seglist, struct ExecBase* sys)
{
    (void)unused;
    (void)seglist;
    struct ExecIFace* exec = (struct ExecIFace*)sys->MainInterface;
    struct Library* library = exec->CreateLibrary(timerDeviceTags);
    if (!library) {
        return NULL;
    }

    struct TimerDevice* base = (struct TimerDevice*)library;
    if (!openTimerClock(&base->clock, sys) || !openWake(base)) {
        if (base->wake.request) {
            exec->FreeSysObject(ASOT_IOREQUEST, base->wake.request);
        }
        if (base->wake.replies) {
            exec->FreeSysObject(ASOT_PORT, base->wake.replies);
        }
        if (base->wake.interrupt) {
            exec->FreeSysObject(ASOT_INTERRUPT, base->wake.interrupt);
        }

        closeTimerClock(&base->clock);
        exec->DeleteLibrary(library);
        return NULL;
    }

    library->lib_Node.ln_Type = NT_DEVICE;
    library->lib_Node.ln_Name = (STRPTR)TIMERNAME;
    library->lib_Version = LIBRARY_VERSION;
    library->lib_Revision = LIBRARY_REVISION;
    library->lib_IdString = (STRPTR)id;
    exec->AddDevice(&base->device);
    return &base->device;
}

// Run after the Classic timer provider and before input.device opens it.
const struct Resident timerResident __attribute__((used)) = {
    RTC_MATCHWORD, (struct Resident*)&timerResident, (APTR)(&timerResident + 1),
    RTF_NATIVE | RTF_COLDSTART, LIBRARY_VERSION, NT_UNKNOWN, 42,
    (STRPTR)name, (STRPTR)id, (APTR)init
};
