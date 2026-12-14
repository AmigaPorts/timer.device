/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "hpet.h"

#include <devices/timer.h>
#include <exec/lists.h>
#include <stdint.h>

struct ExecIFace;

struct TimerSchedule {
    struct ExecIFace* exec;
    struct List elapsed;
    struct List wall;
    uint64_t start;
    uint64_t count;
    uint64_t system_micros;
    uint32_t period;
    uint32_t fraction;
};

// The caller excludes interrupts. The last queue update sampled this same HPET.
static inline uint64_t readScheduleCount(const struct TimerSchedule* schedule, const struct Hpet* hpet)
{
    return readHpetCountFromHigh(hpet, schedule->count >> 32);
}

// The owner serializes requests and wakeups. Sample the HPET before changing
// the queues, then use nextTimerDelay to arm the earliest outstanding request.
void initTimerSchedule(struct TimerSchedule* schedule, struct ExecIFace* exec, uint32_t period,
    uint64_t count, const struct TimeVal* system_time);
void advanceTimerSchedule(struct TimerSchedule* schedule, uint64_t count);
void setTimerSystemTime(struct TimerSchedule* schedule, const struct TimeVal* system_time);
BOOL queueTimerRequest(struct TimerSchedule* schedule, struct TimeRequest* request, ULONG unit);
BOOL cancelTimerRequest(struct TimerSchedule* schedule, struct TimeRequest* request);
void failTimerSchedule(struct TimerSchedule* schedule);
BOOL nextTimerDelay(const struct TimerSchedule* schedule, uint64_t* ticks);

// Requires a configured comparator owned by the caller. A positive result
// means the deadline passed during programming. Re-sample before rearming.
int32_t armTimerSchedule(const struct TimerSchedule* schedule, const struct Hpet* hpet, unsigned comparator);
