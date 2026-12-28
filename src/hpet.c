/* SPDX-License-Identifier: MPL-2.0 */
// HPET 1.0a, sections 2.3 and 2.4.
#include "hpet.h"

#define HPET_CONFIG 0x010
#define HPET_STATUS 0x020
#define HPET_COUNTER 0x0f0
#define HPET_TIMER(n) (0x100 + 0x20 * (n))

static uint32_t littleLong(uint32_t value)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(value);
#else
    return value;
#endif
}

static uint32_t readRegister(const struct Hpet* hpet, unsigned offset)
{
    uint32_t value;

#ifdef __mc68000__
    // HPET requires a full 32-bit access, including when testing a single bit.
    // A memory BTST reads only a byte and is not a valid register transaction.
    __asm__ volatile("move.l %1,%0" : "=d"(value) : "m"(hpet->registers[offset / 4]));
#else
    value = hpet->registers[offset / 4];
#endif

    return littleLong(value);
}

static void writeRegister(const struct Hpet* hpet, unsigned offset, uint32_t value)
{
    hpet->registers[offset / 4] = littleLong(value);
}

static int ready(const struct Hpet* hpet)
{
    return hpet && hpet->registers && hpet->comparator_count && hpet->comparator_count <= 32;
}

int32_t openHpet(volatile void* address, uint32_t size, struct Hpet* hpet)
{
    uintptr_t base = (uintptr_t)address;

    if (!hpet || !base || (base & 1023) || size < 0x100 || size - 1 > (uintptr_t)-1 - base) {
        return HPET_INVALID_ARGUMENT;
    }

    struct Hpet result = {.registers = address};
    uint32_t capabilities = readRegister(&result, 0);
    result.period = readRegister(&result, 4);
    result.comparator_count = ((capabilities >> 8) & 31) + 1;

    if (!(capabilities & 255) || capabilities == UINT32_MAX || !(capabilities & (1u << 13)) || !result.period ||
        result.period > 100000000 || size < HPET_TIMER(result.comparator_count) ||
        !(readRegister(&result, HPET_CONFIG) & 1)) {
        return HPET_NOT_READY;
    }

    *hpet = result;
    return 0;
}

uint64_t readHpetCount(const struct Hpet* hpet)
{
    return readHpetCountFromHigh(hpet, readRegister(hpet, HPET_COUNTER + 4));
}

uint64_t readHpetCountFromHigh(const struct Hpet* hpet, uint32_t high)
{
    for (;;) {
        uint32_t low = readRegister(hpet, HPET_COUNTER);
        uint32_t next_high = readRegister(hpet, HPET_COUNTER + 4);

        if (high == next_high) {
            return ((uint64_t)high << 32) | low;
        }

        high = next_high;
    }
}

uint32_t hpetComparatorRoutes(const struct Hpet* hpet, unsigned timer)
{
    if (!ready(hpet) || timer >= hpet->comparator_count || !(readRegister(hpet, HPET_TIMER(timer)) & (1u << 5))) {
        return 0;
    }

    return readRegister(hpet, HPET_TIMER(timer) + 4);
}

int32_t configureHpetComparator(struct Hpet* hpet, unsigned timer, unsigned gsi)
{
    if (!ready(hpet)) {
        return HPET_NOT_READY;
    }

    if (timer >= hpet->comparator_count || gsi >= 32) {
        return HPET_INVALID_ARGUMENT;
    }

    if (!(hpetComparatorRoutes(hpet, timer) & (1u << gsi)) || (hpet->configured & (1u << timer)) ||
        (readRegister(hpet, HPET_CONFIG) & 3) != 1) {
        return HPET_NOT_READY;
    }

    unsigned offset = HPET_TIMER(timer);
    uint32_t config = readRegister(hpet, offset);

    if (config & 4) {
        return HPET_NOT_READY;
    }

    uint32_t value = (config & ~0x7f4eu) | 2 | (gsi << 9);
    writeRegister(hpet, offset, value);
    writeRegister(hpet, HPET_STATUS, 1u << timer);

    if ((readRegister(hpet, offset) ^ value) & 0x7f4e) {
        writeRegister(hpet, offset, config);
        (void)readRegister(hpet, offset);
        return HPET_NOT_READY;
    }

    hpet->configured |= 1u << timer;
    return 0;
}

int hpetComparatorPending(const struct Hpet* hpet, unsigned timer)
{
    return ready(hpet) && timer < hpet->comparator_count && (hpet->configured & (1u << timer)) &&
        (readRegister(hpet, HPET_STATUS) & (1u << timer));
}

int32_t stopHpetComparator(const struct Hpet* hpet, unsigned timer)
{
    if (!ready(hpet) || timer >= hpet->comparator_count || !(hpet->configured & (1u << timer))) {
        return HPET_NOT_READY;
    }

    unsigned offset = HPET_TIMER(timer);
    writeRegister(hpet, offset, readRegister(hpet, offset) & ~4u);
    writeRegister(hpet, HPET_STATUS, 1u << timer);
    (void)readRegister(hpet, HPET_STATUS);
    return 0;
}

int32_t armHpetComparator(const struct Hpet* hpet, unsigned timer, uint64_t deadline)
{
    int32_t status = stopHpetComparator(hpet, timer);

    if (status) {
        return status;
    }

    if ((int64_t)(readHpetCount(hpet) - deadline) >= 0) {
        return 1;
    }

    unsigned offset = HPET_TIMER(timer);
    // Disable while writing both halves, then clear a possible intermediate
    // match before enabling output. Never disturb another timer's status bit.
    writeRegister(hpet, offset + 8, deadline);
    writeRegister(hpet, offset + 12, deadline >> 32);
    writeRegister(hpet, HPET_STATUS, 1u << timer);
    (void)readRegister(hpet, HPET_STATUS);
    writeRegister(hpet, offset, readRegister(hpet, offset) | 4);
    (void)readRegister(hpet, offset);

    if ((int64_t)(readHpetCount(hpet) - deadline) >= 0) {
        stopHpetComparator(hpet, timer);
        return 1;
    }

    return 0;
}

#ifdef __amigaos4__
uint32_t idleHpetRoutes(const struct Hpet* hpet, unsigned timer, uint32_t* config)
{
    uint32_t routes = hpetComparatorRoutes(hpet, timer);
    if (!routes || (hpet->configured & (1u << timer)) || (readRegister(hpet, HPET_CONFIG) & 3) != 1) {
        return 0;
    }

    uint32_t value = readRegister(hpet, HPET_TIMER(timer));
    if ((value & 4) || (readRegister(hpet, HPET_STATUS) & (1u << timer))) {
        return 0;
    }

    *config = value;
    return routes;
}

int32_t releaseHpetComparator(struct Hpet* hpet, unsigned timer, uint32_t config)
{
    if ((config & 4) || stopHpetComparator(hpet, timer)) {
        return HPET_NOT_READY;
    }

    writeRegister(hpet, HPET_TIMER(timer), config);
    if ((readRegister(hpet, HPET_TIMER(timer)) ^ config) & 0x7f4e) {
        return HPET_NOT_READY;
    }

    hpet->configured &= ~(1u << timer);
    return 0;
}
#endif
