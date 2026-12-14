/* SPDX-License-Identifier: MPL-2.0 */
#include "os4/alarm.h"
#include "os4/interface.h"
#include "os4/io.h"
#include <devices/newstyle.h>
#include <interfaces/devicetree.h>
#include <interfaces/interrupt.h>
#include <stddef.h>
#include <string.h>
#include "hpet.h"
#include <exec/errors.h>
#include <interfaces/exec.h>
#include <stdlib.h>

#define CHECK(condition) do { if (!(condition)) { abort(); } } while (0)

static struct TimerSchedule schedule;
static struct TimeRequest* replies[16];
static unsigned count;

static void newList(struct ExecIFace* self, struct List* list)
{
    CHECK(self);
    list->lh_Head = (struct Node*)&list->lh_Tail;
    list->lh_Tail = NULL;
    list->lh_TailPred = (struct Node*)&list->lh_Head;
}

static void insert(struct ExecIFace* self, struct List* list, struct Node* node, struct Node* previous)
{
    CHECK(self && list && previous);
    node->ln_Succ = previous->ln_Succ;
    node->ln_Pred = previous;
    node->ln_Succ->ln_Pred = node;
    previous->ln_Succ = node;
}

static void removeNode(struct ExecIFace* self, struct Node* node)
{
    CHECK(self && node->ln_Succ && node->ln_Pred);
    node->ln_Succ->ln_Pred = node->ln_Pred;
    node->ln_Pred->ln_Succ = node->ln_Succ;
}

static void reply(struct ExecIFace* self, struct Message* message)
{
    struct TimeRequest* request = (void*)message;
    CHECK(self && count < 16 && message->mn_Node.ln_Type == NT_MESSAGE);
    CHECK(!(request->Request.io_Flags & IOF_QUICK));
    if (request->Request.io_Command == TR_ADDREQUEST) {
        CHECK(!request->Time.Seconds && !request->Time.Microseconds);
    }
    message->mn_Node.ln_Type = NT_REPLYMSG;
    replies[count++] = request;
}

static struct ExecIFace exec = {
    .NewList = newList,
    .Insert = insert,
    .Remove = removeNode,
    .ReplyMsg = reply
};

static void start(uint32_t period, uint64_t ticks)
{
    const struct TimeVal epoch = {.Seconds = 100};

    count = 0;
    initTimerSchedule(&schedule, &exec, period, ticks, &epoch);
}

static void submit(struct TimeRequest* request, ULONG unit, ULONG high, ULONG low)
{
    request->Request.io_Message.mn_Length = sizeof(*request);
    request->Request.io_Command = TR_ADDREQUEST;
    request->Request.io_Flags = IOF_QUICK;
    request->Time.Seconds = high;
    request->Time.Microseconds = low;
    beginTimerRequest(&schedule, &request->Request, unit);
    CHECK(!request->Request.io_Error && !(request->Request.io_Flags & IOF_QUICK));
}

static uint64_t nextDelay(void)
{
    uint64_t ticks;
    CHECK(nextTimerDelay(&schedule, &ticks));
    return ticks;
}

static void empty(void)
{
    uint64_t ticks;
    CHECK(!nextTimerDelay(&schedule, &ticks));
}

static unsigned excluded;

static void disable(struct ExecIFace* self)
{
    CHECK(self == &exec && !excluded);
    ++excluded;
}

static void enable(struct ExecIFace* self)
{
    CHECK(self == &exec && excluded == 1);
    --excluded;
}

static void timerInterface(void)
{
    static uint32_t registers[0x100 / 4];
    struct TimerDevice base = {0};
    struct TimerIFace timer = {0};
    size_t size = sizeof(timer) - offsetof(struct TimerIFace, Obtain);

    memcpy(&timer.Obtain, timerMethods, size);
    CHECK(timerMethods[size / sizeof(APTR)] == (APTR)-1);
    timer.Data.LibBase = (struct Library*)&base;
    CHECK(timer.Obtain() == 0 && timer.Release() == 1);
    CHECK(timer.Data.RefCount == 0);

    struct TimeVal a = {1, 500000}, b = {2, 500000};
    CHECK(timer.CmpTime(&a, &b) == 1 && timer.CmpTime(&b, &a) == -1);
    timer.AddTime(&a, &b);
    CHECK(a.Seconds == 3 && a.Microseconds == 1000000);
    timer.AddTime(&a, &a);
    CHECK(a.Seconds == 7 && a.Microseconds == 1000000);
    timer.SubTime(&a, &a);
    CHECK(!a.Seconds && !a.Microseconds && !timer.CmpTime(&a, &a));
    timer.SubTime(&a, &b);
    CHECK(a.Seconds == UINT32_MAX - 2 && a.Microseconds == 500000);

    exec.Disable = disable;
    exec.Enable = enable;
    base.clock.frequency = 100000000;
    base.clock.hpet.registers = registers;
    base.clock.hpet.period = 10000000;
    const struct TimeVal epoch = {99, 999999};
    uint64_t origin = (UINT64_C(1) << 32) - 25;
    initTimerSchedule(&base.schedule, &exec, base.clock.hpet.period, origin, &epoch);
    registers[0xf4 / 4] = __builtin_bswap32(1);
    registers[0xf0 / 4] = __builtin_bswap32(75);

    // The low word wrapped since the last queue update. A read must retry
    // with the new high word without advancing the schedule itself.
    timer.GetSysTime(&a);
    CHECK(a.Seconds == 100 && !a.Microseconds && !excluded);
    CHECK(base.schedule.count == origin && !base.schedule.fraction);

    advanceTimerSchedule(&base.schedule, origin + 75);
    struct EClockVal raw;
    CHECK(timer.ReadEClock(&raw) == base.clock.frequency);
    CHECK(raw.ev_hi == 1 && raw.ev_lo == 75);
    timer.MicroDelay(0);
    timer.GetUpTime(&a);
    CHECK(a.Seconds == 0 && a.Microseconds == 1);
    timer.GetSysTime(&a);
    CHECK(a.Seconds == 100 && !a.Microseconds && !excluded);
    CHECK(base.schedule.count == origin + 75 && base.schedule.fraction == 750000000);

    advanceTimerSchedule(&base.schedule, origin + 100);
    setTimerSystemTime(&base.schedule, &b);
    timer.GetSysTime(&a);
    CHECK(!timer.CmpTime(&a, &b) && !excluded);
    timer.GetUpTime(&a);
    CHECK(a.Seconds == 0 && a.Microseconds == 1);
}

static void query(void)
{
    struct NSDeviceQueryResult result = {0};
    struct IOStdReq io = {0};
    struct IORequest* base = (struct IORequest*)&io;

    start(10000000, 0);
    io.io_Command = NSCMD_DEVICEQUERY;
    io.io_Flags = IOF_QUICK;
    io.io_Message.mn_Length = sizeof(io) - 1;
    beginTimerRequest(&schedule, base, UNIT_MICROHZ);
    CHECK(io.io_Error == IOERR_BADLENGTH);

    io.io_Message.mn_Length = sizeof(io);
    beginTimerRequest(&schedule, base, UNIT_MICROHZ);
    CHECK(io.io_Error == IOERR_BADADDRESS);

    io.io_Data = &result;
    io.io_Length = sizeof(result) - 1;
    beginTimerRequest(&schedule, base, UNIT_MICROHZ);
    CHECK(io.io_Error == IOERR_BADLENGTH && !result.SizeAvailable);

    io.io_Length = sizeof(result);
    beginTimerRequest(&schedule, base, UNIT_MICROHZ);
    CHECK(!io.io_Error && io.io_Actual == sizeof(result));
    CHECK(!result.DevQueryFormat && result.SizeAvailable == sizeof(result));
    CHECK(result.DeviceType == NSDEVTYPE_TIMER && !result.DeviceSubType);
    CHECK(result.SupportedCommands[0] == TR_ADDREQUEST);
    CHECK(result.SupportedCommands[1] == TR_SETSYSTIME);
    CHECK(result.SupportedCommands[2] == TR_GETSYSTIME);
    CHECK(result.SupportedCommands[3] == NSCMD_DEVICEQUERY && !result.SupportedCommands[4]);
    CHECK(!count && (io.io_Flags & IOF_QUICK));
    empty();
}

static void commands(void)
{
    struct TimeRequest wall = {0}, delay = {0}, clock = {0};
    struct IORequest* io = &clock.Request;

    start(10000000, 0);
    submit(&wall, UNIT_WAITUNTIL, 102, 0);
    submit(&delay, UNIT_MICROHZ, 0, 100000);
    beginTimerRequest(&schedule, &delay.Request, UNIT_MICROHZ);
    CHECK(!count && nextDelay() == 10000000);

    io->io_Message.mn_Length = sizeof(clock);
    io->io_Command = TR_SETSYSTIME;
    io->io_Flags = IOF_QUICK;
    clock.Time.Seconds = 101;
    clock.Time.Microseconds = 1000017;
    beginTimerRequest(&schedule, io, UNIT_VBLANK);
    CHECK(!io->io_Error && count == 1 && replies[0] == &wall);
    CHECK(clock.Time.Seconds == 101 && clock.Time.Microseconds == 1000017);

    advanceTimerSchedule(&schedule, 300);
    io->io_Command = TR_GETSYSTIME;
    io->io_Flags = 0;
    beginTimerRequest(&schedule, io, UNIT_ECLOCK);
    CHECK(!io->io_Error && count == 2 && replies[1] == &clock);
    CHECK(clock.Time.Seconds == 102 && clock.Time.Microseconds == 20);
    CHECK(nextDelay() == 9999700);
    CHECK(cancelTimerRequest(&schedule, &delay));
    CHECK(count == 3 && replies[2] == &delay && delay.Request.io_Error == IOERR_ABORTED);

    io->io_Flags = IOF_QUICK;
    io->io_Message.mn_Length = sizeof(clock) - 1;
    beginTimerRequest(&schedule, io, UNIT_MICROHZ);
    CHECK(io->io_Error == IOERR_BADLENGTH);
    io->io_Message.mn_Length = sizeof(clock);
    io->io_Command = TR_READENTROPY;
    beginTimerRequest(&schedule, io, UNIT_ECLOCK);
    CHECK(io->io_Error == IOERR_NOCMD && !clock.Time.Seconds && !clock.Time.Microseconds);
    beginTimerRequest(&schedule, io, UNIT_ENTROPY);
    CHECK(io->io_Error == IOERR_OPENFAIL && count == 3);
    empty();
}

static void mixedRequests(void)
{
    struct TimeRequest a = {0}, b = {0}, c = {0}, d = {0}, e = {0};

    start(10000000, 50);
    empty();
    submit(&a, UNIT_VBLANK, 0, 100000);
    submit(&b, UNIT_MICROHZ, 0, 10);
    submit(&c, UNIT_WAITECLOCK, 0, 1050);
    submit(&d, UNIT_ECLOCK, 0, 1000);
    submit(&e, UNIT_WAITUNTIL, 100, 8);
    CHECK(!queueTimerRequest(&schedule, &b, UNIT_MICROHZ));
    CHECK(nextDelay() == 800);
    advanceTimerSchedule(&schedule, 849);
    advanceTimerSchedule(&schedule, 849);
    CHECK(!count && nextDelay() == 1);
    advanceTimerSchedule(&schedule, 850);
    CHECK(count == 1 && replies[0] == &e && nextDelay() == 200);
    advanceTimerSchedule(&schedule, 1070);
    CHECK(count == 4 && replies[1] == &b && replies[2] == &c && replies[3] == &d);
    CHECK(nextDelay() == 10000000 - 1020);
    advanceTimerSchedule(&schedule, 10000050);
    CHECK(count == 5 && replies[4] == &a);
    empty();
}

static void cancellation(void)
{
    struct TimeRequest a = {0}, b = {0}, c = {0}, d = {0};

    start(10000000, 0);
    submit(&a, UNIT_ECLOCK, 0, 80);
    submit(&b, UNIT_ECLOCK, 0, 40);
    submit(&c, UNIT_ECLOCK, 0, 60);
    submit(&d, UNIT_WAITUNTIL, 101, 0);
    advanceTimerSchedule(&schedule, 11);
    CHECK(cancelTimerRequest(&schedule, &c));
    CHECK(!cancelTimerRequest(&schedule, &c) && nextDelay() == 29);
    CHECK(cancelTimerRequest(&schedule, &b) && nextDelay() == 69);
    CHECK(cancelTimerRequest(&schedule, &d) && nextDelay() == 69);
    CHECK(count == 3 && replies[0] == &c && replies[1] == &b && replies[2] == &d);
    CHECK(b.Request.io_Error == IOERR_ABORTED && c.Request.io_Error == IOERR_ABORTED);
    advanceTimerSchedule(&schedule, 40);
    CHECK(count == 3 && nextDelay() == 40);
    advanceTimerSchedule(&schedule, 80);
    CHECK(count == 4 && replies[3] == &a && !a.Request.io_Error);
    CHECK(!cancelTimerRequest(&schedule, &a));
    submit(&d, UNIT_MICROHZ, 1, 0);
    CHECK(!d.Request.io_Error && cancelTimerRequest(&schedule, &d));
    empty();
}

static void wallClock(void)
{
    struct TimeRequest a = {0}, b = {0}, c = {0};
    struct TimeVal time = {.Seconds = 95};

    start(30000000, 0);
    submit(&a, UNIT_WAITUNTIL, 100, 1);
    submit(&b, UNIT_MICROHZ, 0, 2);
    submit(&c, UNIT_WAITUNTIL, 100, 1);
    CHECK(nextDelay() == 34);
    advanceTimerSchedule(&schedule, 33);
    CHECK(!count && nextDelay() == 1);
    setTimerSystemTime(&schedule, &time);
    CHECK(!count && nextDelay() == 34);
    advanceTimerSchedule(&schedule, 34);
    time.Seconds = 101;
    setTimerSystemTime(&schedule, &time);
    CHECK(count == 2 && replies[0] == &a && replies[1] == &c && nextDelay() == 33);
    advanceTimerSchedule(&schedule, 67);
    CHECK(count == 3 && replies[2] == &b);
    empty();
}

static void boundaries(void)
{
    struct TimeRequest a = {0}, b = {0};

    start(10000000, UINT64_MAX - 3);
    CHECK(!queueTimerRequest(&schedule, &a, UNIT_MICROHZ));
    a.Request.io_Command = TR_ADDREQUEST;
    CHECK(!queueTimerRequest(&schedule, &a, UNIT_ENTROPY));
    submit(&a, UNIT_WAITECLOCK, 0, 1);
    submit(&a, UNIT_WAITUNTIL, 99, 999999);
    submit(&a, UNIT_MICROHZ, 0, 0);
    CHECK(count == 3);
    submit(&a, UNIT_ECLOCK, UINT32_MAX, UINT32_MAX);
    CHECK(nextDelay() == UINT64_MAX);
    submit(&b, UNIT_ECLOCK, 0, 10);
    advanceTimerSchedule(&schedule, 6);
    CHECK(count == 4 && replies[3] == &b && nextDelay() == UINT64_MAX - 10);
    CHECK(cancelTimerRequest(&schedule, &a));
    submit(&a, UNIT_MICROHZ, UINT32_MAX, 999999);
    CHECK(nextDelay() == UINT64_C(429496729599999900));
    advanceTimerSchedule(&schedule, 6 + nextDelay());
    CHECK(count == 6 && replies[5] == &a);
    empty();
}

static void comparator(void)
{
    // Register storage only. Real interrupt delivery belongs to interrupt.library.
    static uint32_t registers[0x120 / 4] __attribute__((aligned(1024)));
    struct Hpet hpet = {0};
    struct TimeRequest first = {0}, second = {0};
    registers[0] = __builtin_bswap32(0x2001);
    registers[1] = __builtin_bswap32(10000000);
    registers[0x10 / 4] = __builtin_bswap32(1);
    registers[0xf0 / 4] = __builtin_bswap32(1000);
    registers[0x100 / 4] = __builtin_bswap32(0x20);
    registers[0x104 / 4] = __builtin_bswap32(1u << 20);
    CHECK(!openHpet(registers, sizeof(registers), &hpet));
    start(hpet.period, readHpetCount(&hpet));
    CHECK(armTimerSchedule(&schedule, &hpet, 0) == HPET_NOT_READY);
    CHECK(!configureHpetComparator(&hpet, 0, 20));

    submit(&first, UNIT_MICROHZ, 0, 100);
    CHECK(!armTimerSchedule(&schedule, &hpet, 0));
    CHECK(__builtin_bswap32(registers[0x108 / 4]) == 11000);
    submit(&second, UNIT_WAITECLOCK, 0, 1500);
    CHECK(!armTimerSchedule(&schedule, &hpet, 0));
    CHECK(__builtin_bswap32(registers[0x108 / 4]) == 1500);
    CHECK(cancelTimerRequest(&schedule, &second));
    CHECK(!armTimerSchedule(&schedule, &hpet, 0));
    CHECK(__builtin_bswap32(registers[0x108 / 4]) == 11000);

    registers[0xf0 / 4] = __builtin_bswap32(11001);
    CHECK(armTimerSchedule(&schedule, &hpet, 0) == 1);
    CHECK(!(__builtin_bswap32(registers[0x100 / 4]) & 4));
    advanceTimerSchedule(&schedule, readHpetCount(&hpet));
    CHECK(count == 2 && replies[1] == &first);
    submit(&first, UNIT_ECLOCK, UINT32_MAX, UINT32_MAX);
    CHECK(!armTimerSchedule(&schedule, &hpet, 0));
    CHECK(__builtin_bswap32(registers[0x10c / 4]) == 0x80000000);
    CHECK(__builtin_bswap32(registers[0x108 / 4]) == 11000);
    CHECK(nextDelay() == UINT64_MAX);
    CHECK(cancelTimerRequest(&schedule, &first));
    CHECK(!armTimerSchedule(&schedule, &hpet, 0));
    CHECK(!(__builtin_bswap32(registers[0x100 / 4]) & 4));
    empty();
}

static ULONG isa[16][3];
static struct Interrupt* registered;
static unsigned attempts, pending, cleared, open_keys;
static BOOL busy;

static APTR openKey(struct DeviceTreeIFace* self, CONST_STRPTR name)
{
    CHECK(self && !strcmp(name, "/emu68"));
    ++open_keys;
    return isa;
}

static void closeKey(struct DeviceTreeIFace* self, APTR key)
{
    CHECK(self && key == isa && open_keys);
    --open_keys;
}

static APTR findProperty(struct DeviceTreeIFace* self, APTR key, CONST_STRPTR name)
{
    CHECK(self && key == isa && !strcmp(name, "isa-interrupts"));
    return isa;
}

static ULONG length(struct DeviceTreeIFace* self, APTR property)
{
    CHECK(self && property == isa);
    return sizeof(isa);
}

static CONST_APTR data(struct DeviceTreeIFace* self, APTR property)
{
    CHECK(self && property == isa);
    return isa;
}

static LONG addServer(struct InterruptIFace* self, ULONG irq, UBYTE priority, BOOL edge, struct Interrupt* server)
{
    CHECK(self && !registered && !open_keys && priority == 16 && !edge);
    CHECK(irq == 52 || irq == 53);
    ++attempts;
    if (irq == 52) {
        return GIC400_ERR_ALREADY_REGISTERED;
    }

    registered = server;
    return 0;
}

static LONG removeServer(struct InterruptIFace* self, ULONG irq, struct Interrupt* server)
{
    CHECK(self && irq == 53 && registered == server);
    if (busy) {
        return GIC400_ERR_NOT_READY;
    }

    registered = NULL;
    return 0;
}

static LONG setPending(struct InterruptIFace* self, ULONG irq)
{
    CHECK(self && irq == 53 && registered);
    ++pending;
    return 0;
}

static LONG clearPending(struct InterruptIFace* self, ULONG irq)
{
    CHECK(self && irq == 53 && registered);
    ++cleared;
    return 0;
}

static void alarmServer(void)
{
    struct InterruptIFace interrupts = {
        .AddIntServerEx = addServer,
        .RemIntServerEx = removeServer,
        .SetIntPending = setPending,
        .ClearIntPending = clearPending
    };
    struct DeviceTreeIFace tree = {
        .DT_OpenKey = openKey,
        .DT_CloseKey = closeKey,
        .DT_FindProperty = findProperty,
        .DT_GetPropLen = length,
        .DT_GetPropValue = data
    };
    struct TimerAlarm alarm = {0};
    struct TimerClock clock = {.exec = &exec};
    static uint32_t registers[0x140 / 4] __attribute__((aligned(1024)));
    registers[0] = __builtin_bswap32(0x2101);
    registers[1] = __builtin_bswap32(10000000);
    registers[0x10 / 4] = __builtin_bswap32(1);
    registers[0x100 / 4] = __builtin_bswap32(0x24);
    registers[0x104 / 4] = __builtin_bswap32(1u << 17);
    registers[0x120 / 4] = __builtin_bswap32(0x30);
    registers[0x124 / 4] = __builtin_bswap32((1u << 2) | (1u << 18) | (1u << 20) | (1u << 21));
    CHECK(!openHpet(registers, sizeof(registers), &clock.hpet));
    start(clock.hpet.period, 0);
    CHECK(acquireTimerAlarm(&alarm, &clock, &schedule, &tree, &interrupts) == GIC400_ERR_DEVTREE);
    CHECK(!attempts && !open_keys && !registered);

    for (unsigned i = 0; i < 16; ++i) {
        isa[i][0] = i;
        isa[i][1] = i;
    }
    isa[0][1] = 18;
    registers[0x20 / 4] = __builtin_bswap32(2);
    CHECK(acquireTimerAlarm(&alarm, &clock, &schedule, &tree, &interrupts) == GIC400_ERR_NOT_READY);
    CHECK(!attempts && !registered);
    registers[0x20 / 4] = 0;
    CHECK(!acquireTimerAlarm(&alarm, &clock, &schedule, &tree, &interrupts));
    CHECK(registered == &alarm.server && attempts == 2 && alarm.irq == 53 && alarm.comparator == 1);

    struct TimeRequest first = {0}, second = {0};
    submit(&first, UNIT_ECLOCK, 0, 40);
    submit(&second, UNIT_ECLOCK, 0, 90);
    CHECK(!updateTimerAlarm(&alarm));
    CHECK(__builtin_bswap32(registers[0x128 / 4]) == 40);
    CHECK(cancelTimerRequest(&schedule, &first));
    CHECK(!updateTimerAlarm(&alarm));

    // The old interrupt arrived after cancellation. Leave the second request queued.
    typedef ULONG (*Handler)(struct ExceptionContext*, struct ExecBase*, APTR);
    Handler callback = (APTR)registered->is_Code;
    registers[0xf0 / 4] = __builtin_bswap32(40);
    callback(NULL, NULL, registered->is_Data);
    CHECK(!alarm.error && cleared == 1 && count == 1 && replies[0] == &first);
    CHECK(__builtin_bswap32(registers[0x128 / 4]) == 90);
    registers[0xf0 / 4] = __builtin_bswap32(91);
    CHECK(!updateTimerAlarm(&alarm) && pending == 1);
    callback(NULL, NULL, registered->is_Data);
    CHECK(!alarm.error && cleared == 2 && count == 2 && replies[1] == &second);
    empty();

    busy = TRUE;
    CHECK(releaseTimerAlarm(&alarm) == GIC400_ERR_NOT_READY);
    CHECK(registered == &alarm.server && alarm.interrupts == &interrupts);
    CHECK(!clock.hpet.configured && __builtin_bswap32(registers[0x120 / 4]) == 0x30);

    // Simulate a new owner between removal attempts. Neither a stale callback
    // nor a retry may change its configuration.
    CHECK(!configureHpetComparator(&clock.hpet, 1, 20));
    CHECK(!armHpetComparator(&clock.hpet, 1, 200));
    uint32_t config = registers[0x120 / 4];
    callback(NULL, NULL, registered->is_Data);
    CHECK(updateTimerAlarm(&alarm) == GIC400_ERR_NOT_READY);
    busy = FALSE;
    CHECK(!releaseTimerAlarm(&alarm) && !registered && !alarm.interrupts);
    CHECK(clock.hpet.configured == 2 && registers[0x120 / 4] == config);
    CHECK(!releaseHpetComparator(&clock.hpet, 1, 0x30));
    CHECK(__builtin_bswap32(registers[0x100 / 4]) == 0x24);
}

static struct TimeRequest providerRequest;
static struct Message* completion;
static unsigned sends, aborts, causes;

static struct Message* getMessage(struct ExecIFace* self, struct MsgPort* port)
{
    CHECK(self == &exec && excluded && port);
    struct Message* result = completion;
    completion = NULL;
    return result;
}

static void sendWake(struct ExecIFace* self, struct IORequest* io)
{
    CHECK(self == &exec && excluded && io == &providerRequest.Request);
    CHECK(io->io_Command == TR_ADDREQUEST);
    ++sends;
}

static void cancelWake(struct ExecIFace* self, struct IORequest* io)
{
    CHECK(self == &exec && excluded && io == &providerRequest.Request);
    ++aborts;
}

static void cause(struct ExecIFace* self, struct Interrupt* interrupt)
{
    CHECK(self == &exec && excluded && interrupt);
    ++causes;
}

static void openEntropy(struct DeviceManagerInterface* self, struct IORequest* io, ULONG unit, ULONG flags)
{
    CHECK(io->io_Device == (struct Device*)self->Data.LibBase && unit == UNIT_ENTROPY && flags == 7);
    io->io_Error = 0;
}

static void providerWake(void)
{
    struct TimerDevice base = {0};
    struct DeviceManagerInterface manager = {0};
    struct TimeRequest later = {0}, earlier = {0};
    struct MsgPort port = {0};
    struct Interrupt interrupt = {0};
    uint32_t registers[0x120 / 4] = {0};
    const struct TimeVal epoch = {0};

    memcpy(&manager.Obtain, timerManagerMethods, sizeof(manager) - offsetof(struct DeviceManagerInterface, Obtain));
    manager.Data.LibBase = (struct Library*)&base;
    exec.GetMsg = getMessage;
    exec.SendIO = sendWake;
    exec.AbortIO = cancelWake;
    exec.Cause = cause;

    count = 0;
    base.clock.exec = &exec;
    base.clock.hpet.registers = registers;
    initTimerSchedule(&base.schedule, &exec, 10000000, 0, &epoch);
    base.wake.interrupt = &interrupt;
    base.wake.request = &providerRequest;
    base.wake.replies = &port;
    base.alarm.configured = TRUE;

    later.Request.io_Message.mn_Length = earlier.Request.io_Message.mn_Length = sizeof(later);
    later.Request.io_Command = earlier.Request.io_Command = TR_ADDREQUEST;
    manager.Open(&later.Request, UNIT_ECLOCK, 0);
    manager.Open(&earlier.Request, UNIT_ECLOCK, 0);
    later.Time.Microseconds = 2000;
    earlier.Time.Microseconds = 1000;
    manager.BeginIO(&later.Request);
    CHECK(causes == 1 && !sends);
    wakeTimer(NULL, NULL, &base);
    CHECK(sends == 1 && providerRequest.Time.Microseconds == 2000);

    registers[0xf0 / 4] = __builtin_bswap32(50);
    wakeTimer(NULL, NULL, &base);
    CHECK(!aborts && sends == 1);
    manager.BeginIO(&earlier.Request);
    wakeTimer(NULL, NULL, &base);
    wakeTimer(NULL, NULL, &base);
    CHECK(aborts == 1 && sends == 1 && base.wake.cancelling);

    // Reuse is safe only after the cancelled provider request returns.
    providerRequest.Request.io_Error = IOERR_ABORTED;
    completion = &providerRequest.Request.io_Message;
    wakeTimer(NULL, NULL, &base);
    CHECK(sends == 2 && providerRequest.Time.Microseconds == 1000);
    manager.AbortIO(&earlier.Request);
    wakeTimer(NULL, NULL, &base);
    CHECK(aborts == 2 && count == 1 && replies[0] == &earlier);

    // The second abort lost a race to normal completion.
    registers[0xf0 / 4] = __builtin_bswap32(2000);
    providerRequest.Request.io_Error = 0;
    completion = &providerRequest.Request.io_Message;
    wakeTimer(NULL, NULL, &base);
    CHECK(count == 2 && replies[1] == &later && !later.Request.io_Error);
    CHECK(!base.wake.pending && !base.wake.cancelling && sends == 2 && !excluded);

    // A provider error must not strand waiters or leave the request busy.
    later.Time.Microseconds = 2000;
    earlier.Time.Microseconds = 1000;
    manager.BeginIO(&earlier.Request);
    manager.BeginIO(&later.Request);
    wakeTimer(NULL, NULL, &base);
    CHECK(sends == 3 && base.wake.pending);
    providerRequest.Request.io_Error = IOERR_SELFTEST;
    completion = &providerRequest.Request.io_Message;
    wakeTimer(NULL, NULL, &base);
    CHECK(!base.wake.pending && !base.wake.cancelling && sends == 3);
    CHECK(count == 4 && earlier.Request.io_Error == IOERR_SELFTEST && later.Request.io_Error == IOERR_SELFTEST);

    // A later request and an equal deadline both leave the provider armed.
    earlier.Time.Microseconds = 1000;
    manager.BeginIO(&earlier.Request);
    wakeTimer(NULL, NULL, &base);
    unsigned armed = causes;
    CHECK(sends == 4 && base.wake.target == 3000);

    registers[0xf0 / 4] = __builtin_bswap32(2100);
    later.Time.Microseconds = 2000;
    manager.BeginIO(&later.Request);
    manager.AbortIO(&later.Request);
    CHECK(causes == armed && count == 5 && replies[4] == &later);

    later.Time.Microseconds = 900;
    manager.BeginIO(&later.Request);
    manager.AbortIO(&earlier.Request);
    CHECK(causes == armed && count == 6 && replies[5] == &earlier);

    manager.AbortIO(&later.Request);
    CHECK(causes == armed + 1 && count == 7 && replies[6] == &later);
    wakeTimer(NULL, NULL, &base);
    CHECK(aborts == 3 && base.wake.cancelling);
    providerRequest.Request.io_Error = IOERR_ABORTED;
    completion = &providerRequest.Request.io_Message;
    wakeTimer(NULL, NULL, &base);
    CHECK(!base.wake.pending && !base.wake.cancelling && sends == 4 && !excluded);

    manager.Close(&earlier.Request);
    manager.Close(&later.Request);
}

static void deviceManager(void)
{
    struct TimerDevice base = {0};
    struct DeviceManagerInterface manager = {0};
    size_t size = sizeof(manager) - offsetof(struct DeviceManagerInterface, Obtain);
    memcpy(&manager.Obtain, timerManagerMethods, size);
    CHECK(timerManagerMethods[size / sizeof(APTR)] == (APTR)-1);
    manager.Data.LibBase = (struct Library*)&base;
    CHECK(manager.Obtain() == 0 && manager.Release() == 1);

    exec.Forbid = disable;
    exec.Permit = enable;
    exec.Disable = disable;
    exec.Enable = enable;
    base.clock.exec = &exec;
    struct TimeRequest req[UNIT_WAITECLOCK + 1] = {0};
    struct IORequest invalid = {0};
    manager.Open(&invalid, UNIT_MICROHZ, 0);
    CHECK(invalid.io_Error == IOERR_OPENFAIL && !base.device.dd_Library.lib_OpenCnt);

    static uint32_t registers[0x120 / 4] __attribute__((aligned(1024)));
    registers[0] = __builtin_bswap32(0x2001);
    registers[1] = __builtin_bswap32(10000000);
    registers[4] = __builtin_bswap32(1);
    registers[0x100 / 4] = __builtin_bswap32(0x30);
    registers[0x104 / 4] = __builtin_bswap32(1u << 21);
    CHECK(!openHpet(registers, sizeof(registers), &base.clock.hpet));
    struct TimeVal epoch = {100, 0};
    initTimerSchedule(&base.schedule, &exec, base.clock.hpet.period, 0, &epoch);
    CHECK(!configureHpetComparator(&base.clock.hpet, 0, 21));
    base.alarm.clock = &base.clock;
    base.alarm.schedule = &base.schedule;
    base.alarm.configured = TRUE;
    count = 0;

    manager.Open(&invalid, UNIT_ENTROPY, 0);
    CHECK(invalid.io_Error == IOERR_OPENFAIL && invalid.io_Device == (void*)-1);
    struct Device original = {0};
    struct DeviceManagerInterface provider = {0};
    provider.Data.LibBase = &original.dd_Library;
    provider.Open = openEntropy;
    base.wake.provider = &provider;
    manager.Open(&invalid, UNIT_ENTROPY, 7);
    CHECK(!invalid.io_Error && invalid.io_Device == &original && !base.device.dd_Library.lib_OpenCnt);

    for (unsigned i = 0; i <= UNIT_WAITECLOCK; ++i) {
        struct IORequest* io = &req[i].Request;
        io->io_Message.mn_Length = sizeof(req[i]);
        io->io_Command = TR_ADDREQUEST;
        io->io_Flags = IOF_QUICK;
        manager.Open(io, i, 0);
        CHECK(!io->io_Error && io->io_Device == &base.device);
    }

    CHECK(base.device.dd_Library.lib_OpenCnt == 5 && !excluded);
    CHECK(req[UNIT_VBLANK].Request.io_Unit == req[UNIT_MICROHZ].Request.io_Unit);
    struct TimeRequest* later = &req[UNIT_ECLOCK];
    struct TimeRequest* earlier = &req[UNIT_VBLANK];
    later->Time.Microseconds = 2000;
    earlier->Time.Microseconds = 10;
    manager.BeginIO(&later->Request);
    CHECK(__builtin_bswap32(registers[0x108 / 4]) == 2000);
    registers[0xf0 / 4] = __builtin_bswap32(50);
    manager.BeginIO(&earlier->Request);
    CHECK(__builtin_bswap32(registers[0x108 / 4]) == 1050 && !count);
    manager.AbortIO(&earlier->Request);
    manager.AbortIO(&earlier->Request);
    CHECK(count == 1 && replies[0] == earlier && earlier->Request.io_Error == IOERR_ABORTED);
    CHECK(__builtin_bswap32(registers[0x108 / 4]) == 2000);

    // Resubmitting an outstanding message at its deadline returns it once.
    registers[0xf0 / 4] = __builtin_bswap32(2000);
    manager.BeginIO(&later->Request);
    CHECK(count == 2 && replies[1] == later && later->Request.io_Error == IOERR_ABORTED);
    CHECK(!(__builtin_bswap32(registers[0x100 / 4]) & 4));

    // A lost comparator must not strand either kind of wait.
    struct TimeRequest* wall = &req[UNIT_WAITUNTIL];
    wall->Time.Seconds = 102;
    manager.BeginIO(&wall->Request);
    CHECK(!releaseHpetComparator(&base.clock.hpet, 0, 0x30));
    later->Time.Microseconds = 5000;
    manager.BeginIO(&later->Request);
    CHECK(base.alarm.error == HPET_NOT_READY && count == 4);
    CHECK(later->Request.io_Error == IOERR_SELFTEST && wall->Request.io_Error == IOERR_SELFTEST);

    for (unsigned i = 0; i <= UNIT_WAITECLOCK; ++i) {
        CHECK(!manager.Close(&req[i].Request));
        CHECK(req[i].Request.io_Device == (void*)-1 && req[i].Request.io_Unit == (void*)-1);
        CHECK(!base.units[i].unit_OpenCnt || i == UNIT_MICROHZ);
    }
    CHECK(!base.units[UNIT_MICROHZ].unit_OpenCnt && !base.device.dd_Library.lib_OpenCnt && !excluded);
    CHECK(!manager.LibExpunge());
}

int main(void)
{
    timerInterface();
    query();
    commands();
    mixedRequests();
    cancellation();
    wallClock();
    boundaries();
    comparator();
    alarmServer();
    deviceManager();
    providerWake();
    return 0;
}
