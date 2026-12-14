/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/interface.h"

#include <exec/errors.h>
#include <interfaces/exec.h>

// Classic owns the decrementer. Use one raw E-clock request for the next
// deadline, independent of the kernel's CIA-based frequency calibration.
ULONG wakeTimer(struct ExceptionContext* context, struct ExecBase* sys, APTR data)
{
    (void)context;
    (void)sys;
    struct TimerDevice* base = data;
    struct TimerWake* wake = &base->wake;
    struct TimerSchedule* schedule = &base->schedule;
    struct ExecIFace* exec = schedule->exec;
    struct TimeRequest* request = wake->request;

    exec->Disable();
    struct Message* message = exec->GetMsg(wake->replies);
    if (message) {
        LONG error = request->Request.io_Error;
        BOOL aborted = wake->cancelling && error == IOERR_ABORTED;
        wake->pending = FALSE;
        wake->cancelling = FALSE;

        if (error && !aborted) {
            failTimerSchedule(schedule);
            exec->Enable();
            return 0;
        }
    }

    advanceTimerSchedule(schedule, readScheduleCount(schedule, &base->clock.hpet));
    uint64_t ticks;
    BOOL active = nextTimerDelay(schedule, &ticks);
    if (wake->pending) {
        // AbortIO can race completion. Only the reply returns ownership.
        if (!wake->cancelling && (!active || wake->target != schedule->count + ticks)) {
            wake->cancelling = TRUE;
            exec->AbortIO(&request->Request);
        }
    } else if (active) {
        request->Request.io_Command = TR_ADDREQUEST;
        request->Time.Seconds = ticks >> 32;
        request->Time.Microseconds = ticks;
        wake->target = schedule->count + ticks;
        wake->pending = TRUE;
        exec->SendIO(&request->Request);
    }

    exec->Enable();
    return 0;
}
