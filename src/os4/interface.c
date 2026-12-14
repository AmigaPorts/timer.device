/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/interface.h"
#include "time_math.h"

#include <interfaces/exec.h>
#include <stddef.h>

static ULONG obtain(struct TimerIFace* self)
{
    return __atomic_fetch_add(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static ULONG release(struct TimerIFace* self)
{
    return __atomic_fetch_sub(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static void addTime(struct TimerIFace* self, struct TimeVal* dest, const struct TimeVal* src)
{
    (void)self;
    ULONG seconds = dest->Seconds + src->Seconds;
    ULONG micros = dest->Microseconds + src->Microseconds;

    // Classic 53.2 retains exactly one million microseconds in this field.
    if (micros > 1000000) {
        ULONG carry = (micros - 1) / 1000000;
        seconds += carry;
        micros -= carry * 1000000;
    }

    dest->Seconds = seconds;
    dest->Microseconds = micros;
}

static void subTime(struct TimerIFace* self, struct TimeVal* dest, const struct TimeVal* src)
{
    (void)self;
    ULONG seconds = dest->Seconds - src->Seconds;
    ULONG micros = dest->Microseconds - src->Microseconds;

    if (dest->Microseconds < src->Microseconds) {
        --seconds;
        micros += 1000000;
    }

    dest->Seconds = seconds;
    dest->Microseconds = micros;
}

static LONG cmpTime(struct TimerIFace* self, struct TimeVal* dest, const struct TimeVal* src)
{
    (void)self;
    if (dest->Seconds != src->Seconds) {
        return dest->Seconds > src->Seconds ? -1 : 1;
    }

    if (dest->Microseconds != src->Microseconds) {
        return dest->Microseconds > src->Microseconds ? -1 : 1;
    }

    return 0;
}

static ULONG readEClock(struct TimerIFace* self, struct EClockVal* dest)
{
    struct TimerDevice* base = (struct TimerDevice*)self->Data.LibBase;
    uint64_t count = readHpetCount(&base->clock.hpet);

    dest->ev_hi = count >> 32;
    dest->ev_lo = count;
    return base->clock.frequency;
}

static void setTime(struct TimeVal* dest, uint64_t micros)
{
    uint32_t remainder;
    dest->Seconds = timerDivide64(micros, 1000000, &remainder);
    dest->Microseconds = remainder;
}

static void getSysTime(struct TimerIFace* self, struct TimeVal* dest)
{
    struct TimerDevice* base = (struct TimerDevice*)self->Data.LibBase;
    struct TimerSchedule* schedule = &base->schedule;
    struct ExecIFace* exec = schedule->exec;

    // Snapshot the alarm's epoch and counter together. A clock read must
    // neither dequeue requests nor consume the fractional microsecond.
    exec->Disable();
    uint64_t ticks = readScheduleCount(schedule, &base->clock.hpet) - schedule->count;
    uint64_t micros = schedule->system_micros;
    uint32_t fraction = schedule->fraction;
    exec->Enable();

    setTime(dest, micros + timerElapsedMicros(ticks, schedule->period, &fraction));
}

static void getUpTime(struct TimerIFace* self, struct TimeVal* dest)
{
    struct TimerDevice* base = (struct TimerDevice*)self->Data.LibBase;
    uint64_t ticks = readHpetCount(&base->clock.hpet) - base->schedule.start;
    uint32_t fraction = 0;

    setTime(dest, timerElapsedMicros(ticks, base->schedule.period, &fraction));
}

static void microDelay(struct TimerIFace* self, ULONG microseconds)
{
    struct TimerDevice* base = (struct TimerDevice*)self->Data.LibBase;
    const struct Hpet* hpet = &base->clock.hpet;
    uint64_t start = readHpetCount(hpet);
    uint64_t ticks = timerIntervalTicks(microseconds, hpet->period);

    uint64_t now = start;
    while (now - start < ticks) {
        now = readHpetCountFromHigh(hpet, now >> 32);
    }
}

const APTR timerMethods[] = {
    (APTR)obtain, (APTR)release, NULL, NULL,
    (APTR)addTime, (APTR)subTime, (APTR)cmpTime, (APTR)readEClock,
    (APTR)getSysTime, (APTR)getUpTime, (APTR)microDelay, (APTR)-1
};

_Static_assert(sizeof(timerMethods) - sizeof(APTR) ==
    sizeof(struct TimerIFace) - offsetof(struct TimerIFace, Obtain), "Timer interface size");
