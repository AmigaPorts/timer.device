/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/interface.h"
#include "os4/io.h"

#include <exec/errors.h>
#include <interfaces/exec.h>
#include <stddef.h>

static ULONG obtain(struct DeviceManagerInterface* self)
{
    return __atomic_fetch_add(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static ULONG release(struct DeviceManagerInterface* self)
{
    return __atomic_fetch_sub(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static void deviceOpen(struct DeviceManagerInterface* self, struct IORequest* io, ULONG number, ULONG flags)
{
    struct TimerDevice* base = (struct TimerDevice*)self->Data.LibBase;
    struct ExecIFace* exec = base->clock.exec;

    // Entropy belongs to Classic. Keep the provider as the owner of the
    // request so Exec also dispatches I/O and Close to that device.
    if (number == UNIT_ENTROPY && base->wake.provider && base->alarm.configured) {
        io->io_Device = (struct Device*)base->wake.provider->Data.LibBase;
        base->wake.provider->Open(io, number, flags);
        return;
    }

    if (number > UNIT_WAITECLOCK || !base->alarm.configured) {
        io->io_Device = (void*)-1;
        io->io_Unit = (void*)-1;
        io->io_Error = IOERR_OPENFAIL;
        return;
    }

    // Both relative time units use the same microsecond queue on OS4 Classic.
    if (number == UNIT_VBLANK) {
        number = UNIT_MICROHZ;
    }

    exec->Forbid();
    io->io_Device = &base->device;
    io->io_Unit = &base->units[number];
    io->io_Error = 0;
    ++io->io_Unit->unit_OpenCnt;
    ++base->device.dd_Library.lib_OpenCnt;
    exec->Permit();
}

static APTR deviceClose(struct DeviceManagerInterface* self, struct IORequest* io)
{
    struct TimerDevice* base = (struct TimerDevice*)self->Data.LibBase;
    struct ExecIFace* exec = base->clock.exec;

    exec->Forbid();
    --io->io_Unit->unit_OpenCnt;
    --base->device.dd_Library.lib_OpenCnt;
    io->io_Device = (void*)-1;
    io->io_Unit = (void*)-1;
    exec->Permit();
    return NULL;
}

static APTR deviceExpunge(struct DeviceManagerInterface* self)
{
    // The system timer remains available until reset.
    (void)self;
    return NULL;
}

static void refreshAlarm(struct TimerDevice* base)
{
    const struct TimerWake* wake = &base->wake;
    if (!wake->interrupt) {
        updateTimerAlarm(&base->alarm);
        return;
    }

    // The provider replies through PA_SOFTINT, even if AbortIO loses a
    // race with completion. Only a change of deadline needs another Cause.
    uint64_t ticks;
    if (wake->pending && (wake->cancelling ||
        (nextTimerDelay(&base->schedule, &ticks) && wake->target == base->schedule.count + ticks))) {
        return;
    }

    base->clock.exec->Cause(wake->interrupt);
}

static void beginIO(struct DeviceManagerInterface* self, struct IORequest* io)
{
    struct TimerDevice* base = (struct TimerDevice*)self->Data.LibBase;
    struct ExecIFace* exec = base->clock.exec;
    ULONG unit = 0;
    while (unit <= UNIT_WAITECLOCK && io->io_Unit != &base->units[unit]) {
        ++unit;
    }

    exec->Disable();
    // Classic aborts a pending request submitted a second time. Check before
    // advancing the queues so a deadline cannot also complete the same message.
    if (io->io_Message.mn_Node.ln_Type != NT_MESSAGE ||
        !cancelTimerRequest(&base->schedule, (struct TimeRequest*)io)) {
        advanceTimerSchedule(&base->schedule, readScheduleCount(&base->schedule, &base->clock.hpet));
        beginTimerRequest(&base->schedule, io, unit);
    }
    refreshAlarm(base);
    exec->Enable();
}

static void abortIO(struct DeviceManagerInterface* self, struct IORequest* io)
{
    struct TimerDevice* base = (struct TimerDevice*)self->Data.LibBase;
    struct ExecIFace* exec = base->clock.exec;

    exec->Disable();
    if (cancelTimerRequest(&base->schedule, (struct TimeRequest*)io)) {
        advanceTimerSchedule(&base->schedule, readScheduleCount(&base->schedule, &base->clock.hpet));
        refreshAlarm(base);
    }
    exec->Enable();
}

const APTR timerManagerMethods[] = {
    (APTR)obtain, (APTR)release, NULL, NULL,
    (APTR)deviceOpen, (APTR)deviceClose, (APTR)deviceExpunge, NULL,
    (APTR)beginIO, (APTR)abortIO, (APTR)-1
};

_Static_assert(sizeof(timerManagerMethods) - sizeof(APTR) ==
    sizeof(struct DeviceManagerInterface) - offsetof(struct DeviceManagerInterface, Obtain), "Timer manager size");

static const struct TagItem managerTags[] = {
    { MIT_Name, (ULONG)"__device" },
    { MIT_VectorTable, (ULONG)timerManagerMethods },
    { MIT_Version, 1 },
    { TAG_DONE, 0 }
};

static const struct TagItem mainTags[] = {
    { MIT_Name, (ULONG)"main" },
    { MIT_VectorTable, (ULONG)timerMethods },
    { MIT_Version, 1 },
    { TAG_DONE, 0 }
};

static const struct TagItem* const interfaces[] = {managerTags, mainTags, NULL};

const struct TagItem timerDeviceTags[] = {
    { CLT_DataSize, sizeof(struct TimerDevice) },
    { CLT_Interfaces, (ULONG)interfaces },
    { CLT_NoLegacyIFace, TRUE },
    { TAG_DONE, 0 }
};
