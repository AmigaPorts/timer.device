/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdint.h>

struct Hpet {
    volatile uint32_t* registers;
    uint32_t period, configured;
    unsigned comparator_count;
};

enum HpetResult { HPET_NOT_READY = -1, HPET_INVALID_ARGUMENT = -2 };

// Internal device backend, not new public timer vectors. The caller supplies
// an uncached, device-tree-discovered window and retains it for this context's
// lifetime. Probe a running 64-bit counter without writing any register; failure
// leaves output unchanged. Never reset or stop the shared native clock.
int32_t openHpet(volatile void* address, uint32_t size, struct Hpet* hpet);

// Requires a successfully opened context. Read high/low/high to handle rollover
// without stopping the counter or relying on an atomic 64-bit chipset access.
uint64_t readHpetCount(const struct Hpet* hpet);
// high must come from an earlier read of the same running counter.
uint64_t readHpetCountFromHigh(const struct Hpet* hpet, uint32_t high);
uint32_t hpetComparatorRoutes(const struct Hpet* hpet, unsigned timer);

// These operations require exclusive ownership of this comparator only.
// The interrupt line may also serve PCI devices.
// Serialize all users with native interrupts excluded. Other
// comparators and the shared clock are untouched. Ownership/allocation, routing,
// CPU acknowledgement and pending-state updates belong to interrupt.library and
// its caller, not this register backend. Configure only a quiescent comparator;
// legacy replacement must be disabled. Use 64-bit one-shot level delivery over
// a hardware-supported I/O APIC route, never FSB delivery. The chipset can invert
// HPET's active-high output; interrupt.library owns the controller-side polarity.
int32_t configureHpetComparator(struct Hpet* hpet, unsigned timer, unsigned gsi);
int hpetComparatorPending(const struct Hpet* hpet, unsigned timer);
int32_t stopHpetComparator(const struct Hpet* hpet, unsigned timer);

// Absolute deadlines must be within half the counter range of the current count.
// Return 0 when armed, 1 when already due (including during programming), or a
// negative error. On 1 the comparator is stopped: publish pending through
// interrupt.library. Stop/replacement cannot recall an already accepted IRQ;
// the timer callback must recheck its current request queue.
int32_t armHpetComparator(const struct Hpet* hpet, unsigned timer, uint64_t deadline);

#ifdef __amigaos4__
// OS4 modules can release their comparator independently of the clock.
uint32_t idleHpetRoutes(const struct Hpet* hpet, unsigned timer, uint32_t* config);
int32_t releaseHpetComparator(struct Hpet* hpet, unsigned timer, uint32_t config);
#endif
