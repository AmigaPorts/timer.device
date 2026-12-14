/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "os4/schedule.h"

// The unit is resolved by OpenDevice. As with cancelTimerRequest, serialize
// with the alarm, sample the clock first and rearm after changing the queues.
void beginTimerRequest(struct TimerSchedule* schedule, struct IORequest* io, ULONG unit);
