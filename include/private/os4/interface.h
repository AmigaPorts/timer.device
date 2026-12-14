/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "os4/alarm.h"

#include <exec/devices.h>
#include <interfaces/timer.h>
#include <utility/tagitem.h>

struct TimerWake {
    struct Interrupt* interrupt;
    struct MsgPort* replies;
    struct TimeRequest* request;
    struct DeviceManagerInterface* provider;
    uint64_t target;
    BOOL pending;
    BOOL cancelling;
};

struct TimerDevice {
    struct Device device;
    struct TimerClock clock;
    struct TimerSchedule schedule;
    struct TimerAlarm alarm;
    struct TimerWake wake;
    struct Unit units[UNIT_WAITECLOCK + 1];
};

extern const APTR timerManagerMethods[];
extern const APTR timerMethods[];
extern const struct TagItem timerDeviceTags[];

ULONG wakeTimer(struct ExceptionContext* context, struct ExecBase* sys, APTR data);
