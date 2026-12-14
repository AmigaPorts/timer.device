/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/interrupts.h>
#include "os4/clock.h"
#include "os4/schedule.h"

struct DeviceTreeIFace;
struct InterruptIFace;

struct TimerAlarm {
    struct Interrupt server;
    struct InterruptIFace* interrupts;
    struct TimerClock* clock;
    struct TimerSchedule* schedule;
    ULONG comparator;
    ULONG irq;
    ULONG saved_config;
    BOOL configured;
    LONG error;
};

// Caller excludes interrupts and retains the dependencies until release succeeds.
// Start with an empty alarm. If rollback fails, interrupts remains set and the
// owner must retry release before discarding the callback or the clock.
LONG acquireTimerAlarm(struct TimerAlarm* alarm, struct TimerClock* clock, struct TimerSchedule* schedule,
    struct DeviceTreeIFace* tree, struct InterruptIFace* interrupts);
LONG updateTimerAlarm(struct TimerAlarm* alarm);
LONG releaseTimerAlarm(struct TimerAlarm* alarm);
