/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "hpet.h"
#include <exec/types.h>

struct ExecBase;

struct TimerClock {
    struct Hpet hpet;
    struct ExecIFace* exec;
    struct MMUIFace* mmu;
    ULONG page_size;
    APTR owned[2];
    ULONG frequency;
};

// Supply an empty clock. Stop and release any comparators before closing it.
BOOL openTimerClock(struct TimerClock* clock, struct ExecBase* sys);
void closeTimerClock(struct TimerClock* clock);
