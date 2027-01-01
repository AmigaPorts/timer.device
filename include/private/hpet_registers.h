/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "hpet.h"

#define HPET_TIMER(n) (0x100 + 0x20 * (n))

static inline uint32_t littleLong(uint32_t value)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(value);
#else
    return value;
#endif
}

static inline uint32_t readRegister(const struct Hpet* hpet, unsigned offset)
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

struct HpetMessages {
    uint32_t capable;
    uint32_t selected;
    uint32_t armed;
};

// HPET 1.0a, timer configuration bits 15, 14 and 2. Open the block first
// so the mapped extent covers the live comparator count. Even a 32-bit
// comparator with no GSI routes can be a message source.
static inline int32_t readHpetMessages(const struct Hpet* hpet, struct HpetMessages* output)
{
    if (!output || !hpet || !hpet->registers || !hpet->comparator_count || hpet->comparator_count > 32) {
        return HPET_INVALID_ARGUMENT;
    }

    struct HpetMessages result = {0};

    for (unsigned i = 0; i < hpet->comparator_count; ++i) {
        uint32_t config = readRegister(hpet, HPET_TIMER(i));
        uint32_t bit = 1u << i;

        if (config == UINT32_MAX) {
            return HPET_NOT_READY;
        }

        if (config & (1u << 15)) {
            result.capable |= bit;
        }
        if (config & (1u << 14)) {
            if (!(result.capable & bit)) {
                return HPET_NOT_READY;
            }

            result.selected |= bit;
            if (config & 4) {
                result.armed |= bit;
            }
        }
    }

    *output = result;
    return 0;
}
