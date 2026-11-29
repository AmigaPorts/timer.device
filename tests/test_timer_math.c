/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "time_math.h"

static uint64_t randomValue(void)
{
    static uint64_t state = UINT64_C(0x5968793572411038);
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

int main(void)
{
    const uint32_t periods[] = {232831, 10000000, 69841279, 100000000, UINT32_MAX};
    for (unsigned p = 0; p < sizeof(periods) / sizeof(periods[0]); ++p) {
        uint32_t period = periods[p];
        for (unsigned i = 0; i < 100000; ++i) {
            uint64_t value = randomValue();
            uint32_t divisor = randomValue() | 1, rest;
            assert(timerDivide64(value, divisor, &rest) == value / divisor);
            assert(rest == value % divisor);
            assert(timerMultiply64(value, divisor) == value * divisor);
            uint32_t fraction = randomValue() % 1000000000;
            __uint128_t expected = (__uint128_t)value * period + fraction;
            assert(timerElapsedMicros(value, period, &fraction) == (uint64_t)(expected / 1000000000));
            assert(fraction == expected % 1000000000);
            expected = ((__uint128_t)value * 1000000000 + period - 1) / period;
            assert(timerIntervalTicks(value, period) == (uint64_t)expected);
        }
        uint32_t fraction = 0;
        uint64_t elapsed = 0, total = 0;
        for (unsigned i = 0; i < 10000; ++i) {
            uint32_t ticks = randomValue();
            total += ticks;
            elapsed += timerElapsedMicros(ticks, period, &fraction);
            assert(elapsed == (__uint128_t)total * period / 1000000000);
            assert(fraction == (__uint128_t)total * period % 1000000000);
        }
    }
    puts("PASS: timer scaling, carried precision, division and rounded deadlines against 128-bit arithmetic");
}
