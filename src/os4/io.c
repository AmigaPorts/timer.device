/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/io.h"

#include <devices/newstyle.h>
#include <exec/errors.h>
#include <interfaces/exec.h>

static const UWORD commands[] = {TR_ADDREQUEST, TR_SETSYSTIME, TR_GETSYSTIME, NSCMD_DEVICEQUERY, 0};

static BYTE queryDevice(struct IOStdReq* io)
{
    if (io->io_Message.mn_Length < sizeof(*io)) {
        return IOERR_BADLENGTH;
    }

    struct NSDeviceQueryResult* result = io->io_Data;
    if (!result) {
        return IOERR_BADADDRESS;
    }
    if (io->io_Length < sizeof(*result)) {
        return IOERR_BADLENGTH;
    }

    result->DevQueryFormat = 0;
    result->SizeAvailable = sizeof(*result);
    result->DeviceType = NSDEVTYPE_TIMER;
    result->DeviceSubType = 0;
    result->SupportedCommands = (UWORD*)commands;
    io->io_Actual = sizeof(*result);
    return 0;
}

void beginTimerRequest(struct TimerSchedule* schedule, struct IORequest* io, ULONG unit)
{
    struct TimeRequest* request = (struct TimeRequest*)io;

    if (unit > UNIT_WAITECLOCK) {
        io->io_Error = IOERR_OPENFAIL;
    } else if (io->io_Command == NSCMD_DEVICEQUERY) {
        io->io_Error = queryDevice((struct IOStdReq*)io);
    } else if (io->io_Message.mn_Length < sizeof(*request)) {
        io->io_Error = IOERR_BADLENGTH;
    } else if (io->io_Command == TR_ADDREQUEST) {
        // The queue owns the reply, including an already expired deadline.
        // A second submission of a pending request must not reply twice.
        queueTimerRequest(schedule, request, unit);
        return;
    } else if (io->io_Command == TR_GETSYSTIME) {
        request->Time.Seconds = schedule->system_micros / 1000000;
        request->Time.Microseconds = schedule->system_micros % 1000000;
        io->io_Error = 0;
    } else if (io->io_Command == TR_SETSYSTIME) {
        setTimerSystemTime(schedule, &request->Time);
        io->io_Error = 0;
    } else {
        request->Time.Seconds = 0;
        request->Time.Microseconds = 0;
        io->io_Error = IOERR_NOCMD;
    }

    io->io_Message.mn_Node.ln_Type = NT_MESSAGE;
    if (!(io->io_Flags & IOF_QUICK)) {
        schedule->exec->ReplyMsg(&io->io_Message);
    }
}
