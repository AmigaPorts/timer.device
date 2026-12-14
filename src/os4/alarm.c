/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/alarm.h"
#include "hpet_routes.h"

#include <interfaces/interrupt.h>

LONG updateTimerAlarm(struct TimerAlarm* alarm)
{
    if (!alarm || !alarm->configured) {
        return GIC400_ERR_NOT_READY;
    }

    LONG status = armTimerSchedule(alarm->schedule, &alarm->clock->hpet, alarm->comparator);
    if (status > 0) {
        // The deadline passed during programming. Let the interrupt controller
        // deliver it in the same context as an ordinary comparator match.
        status = alarm->interrupts->SetIntPending(alarm->irq);
    }

    alarm->error = status;
    if (status) {
        // No wakeup is guaranteed after a failed arm. Return all waiters
        // to their owners instead of leaving them blocked indefinitely.
        failTimerSchedule(alarm->schedule);
    }
    return status;
}

static ULONG timerInterrupt(struct ExceptionContext* context, struct ExecBase* sys, APTR data)
{
    (void)context;
    (void)sys;
    struct TimerAlarm* alarm = data;
    if (!alarm->configured) {
        return 0;
    }

    struct Hpet* hpet = &alarm->clock->hpet;

    // Drop the level before acknowledging it. A cancelled request can still
    // have an interrupt in flight, so always check the current queue.
    alarm->error = stopHpetComparator(hpet, alarm->comparator);
    if (!alarm->error) {
        alarm->error = alarm->interrupts->ClearIntPending(alarm->irq);
    }

    if (!alarm->error) {
        advanceTimerSchedule(alarm->schedule, readScheduleCount(alarm->schedule, hpet));
        updateTimerAlarm(alarm);
    } else {
        failTimerSchedule(alarm->schedule);
    }

    return 0;
}

LONG releaseTimerAlarm(struct TimerAlarm* alarm)
{
    if (!alarm || !alarm->interrupts) {
        return GIC400_ERR_NOT_READY;
    }

    struct Hpet* hpet = &alarm->clock->hpet;
    LONG status = 0;
    if (alarm->configured) {
        status = releaseHpetComparator(hpet, alarm->comparator, alarm->saved_config);
        if (status) {
            return status;
        }

        // A failed server removal may be retried after another owner has
        // acquired this comparator. Only release our own registration then.
        alarm->configured = FALSE;
    }

    status = alarm->interrupts->ClearIntPending(alarm->irq);
    if (!status) {
        status = alarm->interrupts->RemIntServerEx(alarm->irq, &alarm->server);
    }
    if (!status) {
        *alarm = (struct TimerAlarm){0};
    }

    return status;
}

LONG acquireTimerAlarm(struct TimerAlarm* alarm, struct TimerClock* clock, struct TimerSchedule* schedule,
    struct DeviceTreeIFace* tree, struct InterruptIFace* interrupts)
{
    if (!alarm || alarm->interrupts || !clock || !schedule || !tree || !interrupts ||
        !clock->exec || clock->exec != schedule->exec || clock->hpet.period != schedule->period) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    ULONG excluded;
    if (!excludedHpetRoutes(tree, &excluded)) {
        return GIC400_ERR_DEVTREE;
    }

    struct Hpet* hpet = &clock->hpet;
    for (unsigned timer = 0; timer < hpet->comparator_count; ++timer) {
        uint32_t config;
        uint32_t routes = idleHpetRoutes(hpet, timer, &config) & ~excluded;
        for (unsigned gsi = 0; gsi < 32; ++gsi) {
            if (!(routes & (1u << gsi))) {
                continue;
            }

            // As on 68k, interrupt.library owns pin polarity and routing.
            ULONG irq = 32 + gsi;
            alarm->server.is_Node.ln_Type = NT_INTERRUPT;
            alarm->server.is_Node.ln_Name = (STRPTR)"timer.device";
            alarm->server.is_Data = alarm;
            alarm->server.is_Code = (APTR)timerInterrupt;
            if (interrupts->AddIntServerEx(irq, 16, FALSE, &alarm->server)) {
                continue;
            }

            alarm->clock = clock;
            alarm->schedule = schedule;
            alarm->interrupts = interrupts;
            alarm->comparator = timer;
            alarm->irq = irq;
            alarm->saved_config = config;
            if (!configureHpetComparator(hpet, timer, gsi)) {
                alarm->configured = TRUE;
                return 0;
            }

            LONG status = releaseTimerAlarm(alarm);
            if (status) {
                return status;
            }
        }
    }

    return GIC400_ERR_NOT_READY;
}
