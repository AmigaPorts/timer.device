/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdint.h>

// Full-width arithmetic without a compiler-runtime dependency. The 68020+
// instructions retain the native counter's precision with two word operations.
static inline uint64_t timerMultiply32(uint32_t left, uint32_t right)
{
#ifdef __mc68000__
    uint32_t high;
    __asm__("mulu.l %2,%0:%1" : "=&d"(high), "+&d"(left) : "d"(right) : "cc");
    return ((uint64_t)high << 32) | left;
#else
    return (uint64_t)left * right;
#endif
}

static inline uint64_t timerMultiply64(uint64_t value, uint32_t factor)
{
    return timerMultiply32(value, factor) + ((uint64_t)((uint32_t)(value >> 32) * factor) << 32);
}

static inline uint64_t timerDivide64(uint64_t value, uint32_t divisor, uint32_t* remainder)
{
#ifdef __mc68000__
    uint32_t high = value >> 32, low = value;
    uint32_t quotient = high / divisor, rest = high % divisor;
    __asm__("divu.l %2,%1:%0" : "+&d"(low), "+&d"(rest) : "d"(divisor) : "cc");
    uint64_t result = ((uint64_t)quotient << 32) | low;
#else
    uint64_t result = value / divisor;
    // The remainder fits in one word. Recover it modulo 2^32 instead of
    // issuing a second full-width division on 32-bit PowerPC.
    uint32_t rest = (uint32_t)value - (uint32_t)result * divisor;
#endif
    if (remainder) {
        *remainder = rest;
    }

    return result;
}

// Preserve the fractional microsecond across samples, including long intervals
// with guest interrupts disabled. HPET's advertised period is in femtoseconds.
static inline uint64_t timerElapsedMicros(uint64_t ticks, uint32_t period, uint32_t* fraction)
{
    // A word-sized sample and its carried fraction fit in one product.
    if (ticks <= UINT32_MAX) {
        return timerDivide64(timerMultiply32(ticks, period) + *fraction, 1000000000u, fraction);
    }

    uint32_t rest;
    uint64_t whole = timerMultiply64(timerDivide64(ticks, 1000000000u, &rest), period);
    uint64_t part = timerMultiply32(rest, period) + *fraction;
    return whole + timerDivide64(part, 1000000000u, fraction);
}

static inline uint64_t timerIntervalTicks(uint64_t micros, uint32_t period)
{
    if (micros <= UINT32_MAX) {
        return timerDivide64(timerMultiply32(micros, 1000000000u) + period - 1, period, 0);
    }

    uint32_t rest;
    uint64_t whole = timerMultiply64(timerDivide64(micros, period, &rest), 1000000000u);
    return whole + timerDivide64(timerMultiply32(rest, 1000000000u) + period - 1, period, 0);
}
