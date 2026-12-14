/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/schedule.h"
#include "hpet.h"
#include "time_math.h"

#include <exec/errors.h>
#include <interfaces/exec.h>

static uint64_t micros(const struct TimeVal* time)
{
    return timerMultiply32(time->Seconds, 1000000) + time->Microseconds;
}

// The device owns Time while the request is pending. Elapsed requests store
// ticks from their predecessor, wall requests store absolute microseconds.
static uint64_t value(const struct TimeRequest* request)
{
    return ((uint64_t)request->Time.Seconds << 32) | request->Time.Microseconds;
}

static void setValue(struct TimeRequest* request, uint64_t amount)
{
    request->Time.Seconds = amount >> 32;
    request->Time.Microseconds = amount;
}

static void reply(struct TimerSchedule* schedule, struct TimeRequest* request, BYTE error)
{
    request->Request.io_Error = error;
    setValue(request, 0);
    schedule->exec->ReplyMsg(&request->Request.io_Message);
}

static void expireWall(struct TimerSchedule* schedule)
{
    struct Node* head;
    while ((head = schedule->wall.lh_Head)->ln_Succ) {
        struct TimeRequest* request = (void*)head;
        if (value(request) > schedule->system_micros) {
            break;
        }

        schedule->exec->Remove(head);
        reply(schedule, request, 0);
    }
}

void setTimerSystemTime(struct TimerSchedule* schedule, const struct TimeVal* system_time)
{
    schedule->system_micros = micros(system_time);
    schedule->fraction = 0;
    expireWall(schedule);
}

void initTimerSchedule(struct TimerSchedule* schedule, struct ExecIFace* exec, uint32_t period,
    uint64_t count, const struct TimeVal* system_time)
{
    schedule->exec = exec;
    schedule->period = period;
    schedule->start = count;
    schedule->count = count;
    exec->NewList(&schedule->elapsed);
    exec->NewList(&schedule->wall);
    setTimerSystemTime(schedule, system_time);
}

void advanceTimerSchedule(struct TimerSchedule* schedule, uint64_t count)
{
    uint64_t ticks = count - schedule->count;
    schedule->count = count;
    schedule->system_micros += timerElapsedMicros(ticks, schedule->period, &schedule->fraction);

    struct Node* head;
    while ((head = schedule->elapsed.lh_Head)->ln_Succ) {
        struct TimeRequest* request = (void*)head;
        uint64_t delay = value(request);
        if (ticks < delay) {
            setValue(request, delay - ticks);
            break;
        }

        ticks -= delay;
        schedule->exec->Remove(head);
        reply(schedule, request, 0);
    }

    expireWall(schedule);
}

static BOOL contains(const struct List* list, const struct Node* target)
{
    for (const struct Node* node = list->lh_Head; node->ln_Succ; node = node->ln_Succ) {
        if (node == target) {
            return TRUE;
        }
    }

    return FALSE;
}

BOOL queueTimerRequest(struct TimerSchedule* schedule, struct TimeRequest* request, ULONG unit)
{
    struct IORequest* io = &request->Request;
    struct Node* node = &io->io_Message.mn_Node;
    if (io->io_Command != TR_ADDREQUEST || (node->ln_Type == NT_MESSAGE &&
        (contains(&schedule->elapsed, node) || contains(&schedule->wall, node)))) {
        return FALSE;
    }

    uint64_t amount;
    BOOL wall = unit == UNIT_WAITUNTIL;
    switch (unit) {
        case UNIT_MICROHZ:
        case UNIT_VBLANK:
            amount = timerIntervalTicks(micros(&request->Time), schedule->period);
            break;
        case UNIT_ECLOCK:
            amount = value(request);
            break;
        case UNIT_WAITECLOCK:
            amount = value(request);
            amount = amount > schedule->count ? amount - schedule->count : 0;
            break;
        case UNIT_WAITUNTIL:
            amount = micros(&request->Time);
            break;
        default:
            return FALSE;
    }

    node->ln_Type = NT_MESSAGE;
    io->io_Flags &= ~IOF_QUICK;
    io->io_Error = 0;
    if (amount <= (wall ? schedule->system_micros : 0)) {
        reply(schedule, request, 0);
        return TRUE;
    }

    struct List* list = wall ? &schedule->wall : &schedule->elapsed;
    struct Node* next = list->lh_Head;
    while (next->ln_Succ) {
        struct TimeRequest* other = (void*)next;
        uint64_t current = value(other);
        if (current > amount) {
            if (!wall) {
                setValue(other, current - amount);
            }
            break;
        }

        if (!wall) {
            amount -= current;
        }
        next = next->ln_Succ;
    }

    setValue(request, amount);
    schedule->exec->Insert(list, node, next->ln_Pred);
    return TRUE;
}

BOOL cancelTimerRequest(struct TimerSchedule* schedule, struct TimeRequest* request)
{
    struct Node* node = &request->Request.io_Message.mn_Node;
    if (contains(&schedule->elapsed, node)) {
        if (node->ln_Succ->ln_Succ) {
            struct TimeRequest* next = (void*)node->ln_Succ;
            setValue(next, value(next) + value(request));
        }
    } else if (!contains(&schedule->wall, node)) {
        return FALSE;
    }

    schedule->exec->Remove(node);
    reply(schedule, request, IOERR_ABORTED);
    return TRUE;
}

void failTimerSchedule(struct TimerSchedule* schedule)
{
    struct List* queues[] = {&schedule->elapsed, &schedule->wall};
    for (unsigned i = 0; i < 2; ++i) {
        struct Node* head;
        while ((head = queues[i]->lh_Head)->ln_Succ) {
            schedule->exec->Remove(head);
            reply(schedule, (struct TimeRequest*)head, IOERR_SELFTEST);
        }
    }
}

BOOL nextTimerDelay(const struct TimerSchedule* schedule, uint64_t* ticks)
{
    struct Node* elapsed = schedule->elapsed.lh_Head;
    struct Node* wall = schedule->wall.lh_Head;
    if (!elapsed->ln_Succ && !wall->ln_Succ) {
        return FALSE;
    }

    uint64_t delay = elapsed->ln_Succ ? value((void*)elapsed) : UINT64_MAX;
    if (wall->ln_Succ) {
        // Subtract the accumulated fraction before rounding up. Split off
        // whole groups first so even a multi-year wait fits in 64 bits.
        uint64_t remaining = value((void*)wall) - schedule->system_micros;
        uint32_t rest;
        uint64_t groups = timerDivide64(remaining - 1, schedule->period, &rest);
        uint64_t part = timerMultiply32(rest + 1, 1000000000) - schedule->fraction;
        uint64_t deadline = timerMultiply64(groups, 1000000000) +
            timerDivide64(part + schedule->period - 1, schedule->period, NULL);
        if (deadline < delay) {
            delay = deadline;
        }
    }

    *ticks = delay;
    return TRUE;
}

int32_t armTimerSchedule(const struct TimerSchedule* schedule, const struct Hpet* hpet, unsigned comparator)
{
    uint64_t ticks;
    if (!nextTimerDelay(schedule, &ticks)) {
        return stopHpetComparator(hpet, comparator);
    }

    // The comparator uses signed differences to detect a missed deadline.
    // Split longer intervals without shortening the queued request.
    if (ticks > INT64_MAX) {
        ticks = INT64_MAX;
    }

    return armHpetComparator(hpet, comparator, schedule->count + ticks);
}
