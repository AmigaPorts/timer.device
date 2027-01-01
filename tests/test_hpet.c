/* SPDX-License-Identifier: MPL-2.0 */
// Check register values in memory. The fixture does not model W1C or interrupt delivery.
#include <stdint.h>
#include "hpet_registers.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int condition, unsigned line)
{
    if (condition) {
        return;
    }
    fprintf(stderr, "HPET register test line %u\n", line);
    exit(1);
}
#define CHECK(c) check(!!(c), __LINE__)

static void put(uint8_t* bytes, unsigned offset, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) {
        bytes[offset + i] = value >> (8 * i);
    }
}

static uint32_t get(const uint8_t* bytes, unsigned offset)
{
    return bytes[offset] | ((uint32_t)bytes[offset + 1] << 8) | ((uint32_t)bytes[offset + 2] << 16) |
        ((uint32_t)bytes[offset + 3] << 24);
}

static void checkMessages(uint8_t* bytes)
{
    memset(bytes, 0, 0x500);
    // R230 hardware advertises eight comparators despite three in ACPI.
    // The configuration values below are synthetic.
    put(bytes, 0, 0x8086a701);
    put(bytes, 4, 10000000);
    put(bytes, 0x10, 1);
    put(bytes, 0x100, 0x24);   // Ordinary armed GSI.
    put(bytes, 0x120, 0x8000); // 32-bit comparator without GSI routes.
    put(bytes, 0x160, 0xc020);
    put(bytes, 0x1e0, 0xc004);

    struct Hpet hpet = {0};
    struct HpetMessages messages = {0};
    CHECK(readHpetMessages(&hpet, &messages) == HPET_INVALID_ARGUMENT);
    CHECK(openHpet(bytes, 0x160, &hpet) == HPET_NOT_READY);
    CHECK(!openHpet(bytes, 0x200, &hpet) && hpet.comparator_count == 8);
    CHECK(readHpetMessages(&hpet, NULL) == HPET_INVALID_ARGUMENT);

    uint8_t before[0x500];
    memcpy(before, bytes, sizeof(before));
    CHECK(!readHpetMessages(&hpet, &messages));
    CHECK(messages.capable == 0x8a && messages.selected == 0x88 && messages.armed == 0x80);
    CHECK(!memcmp(before, bytes, sizeof(before)) && !hpet.configured);

    // A bad final read must not publish the first seven results.
    put(bytes, 0x1e0, UINT32_MAX);
    CHECK(readHpetMessages(&hpet, &messages) == HPET_NOT_READY);
    put(bytes, 0x1e0, 0x4004);
    CHECK(readHpetMessages(&hpet, &messages) == HPET_NOT_READY);
    CHECK(messages.capable == 0x8a && messages.selected == 0x88 && messages.armed == 0x80);

    put(bytes, 0, 0x1234bf01);
    put(bytes, 0x1e0, 0);
    put(bytes, 0x4e0, 0xc004);
    CHECK(!openHpet(bytes, 0x500, &hpet));
    CHECK(!readHpetMessages(&hpet, &messages));
    CHECK(messages.capable == 0x8000000a && messages.selected == 0x80000008 && messages.armed == 0x80000000);
}

static void run(uint8_t* bytes)
{
    for (unsigned i = 0; i < 0x500; ++i) {
        bytes[i] = 0;
    }
    put(bytes, 0, 0x1234a201);
    put(bytes, 4, 10000000);
    put(bytes, 0x10, 0x80000001);
    put(bytes, 0xf0, 0x76543210);
    put(bytes, 0xf4, 0xabcdef01);
    put(bytes, 0x100, 0x81234178);
    put(bytes, 0x104, 0x00800004);
    put(bytes, 0x124, UINT32_MAX); // Timer 1 is 32-bit despite its route bitmap.
    struct Hpet hpet = {0};
    CHECK(openHpet(NULL, 0x500, &hpet) == HPET_INVALID_ARGUMENT);
    CHECK(openHpet(bytes + 4, 0x500, &hpet) == HPET_INVALID_ARGUMENT);
    CHECK(openHpet(bytes, 0xff, &hpet) == HPET_INVALID_ARGUMENT);
    CHECK(openHpet(bytes, 0x500, NULL) == HPET_INVALID_ARGUMENT);
    CHECK(openHpet(bytes, 0x15f, &hpet) == HPET_NOT_READY && !hpet.registers);
    put(bytes, 0x10, 0x80000000);
    CHECK(openHpet(bytes, 0x500, &hpet) == HPET_NOT_READY && !hpet.registers);
    put(bytes, 0x10, 0x80000001);
    const uint32_t bad_ids[] = {0, UINT32_MAX, 0x12348201, 0x1234a200};
    for (unsigned i = 0; i < 4; ++i) {
        put(bytes, 0, bad_ids[i]);
        CHECK(openHpet(bytes, 0x500, &hpet) == HPET_NOT_READY && !hpet.registers);
    }
    put(bytes, 0, 0x1234a201);
    const uint32_t bad_periods[] = {0, 100000001, UINT32_MAX};
    for (unsigned i = 0; i < 3; ++i) {
        put(bytes, 4, bad_periods[i]);
        CHECK(openHpet(bytes, 0x500, &hpet) == HPET_NOT_READY && !hpet.registers);
    }
    put(bytes, 4, 10000000);
    CHECK(!openHpet(bytes, 0x500, &hpet));
    CHECK(hpet.period == 10000000 && hpet.comparator_count == 3 && !hpet.configured);
    CHECK(readHpetCount(&hpet) == UINT64_C(0xabcdef0176543210));
    CHECK(hpetComparatorRoutes(&hpet, 0) == 0x00800004);
    CHECK(!hpetComparatorRoutes(&hpet, 1) && !hpetComparatorRoutes(&hpet, 3));
    CHECK(!hpetComparatorRoutes(&hpet, 32) && !hpetComparatorRoutes(NULL, 0));
    CHECK(configureHpetComparator(&hpet, 32, 23) == HPET_INVALID_ARGUMENT);
    CHECK(configureHpetComparator(&hpet, 0, 32) == HPET_INVALID_ARGUMENT);
    CHECK(configureHpetComparator(&hpet, 0, 3) == HPET_NOT_READY);
    CHECK(configureHpetComparator(&hpet, 1, 23) == HPET_NOT_READY);
    CHECK(stopHpetComparator(&hpet, 0) == HPET_NOT_READY);
    CHECK(armHpetComparator(&hpet, 0, 123) == HPET_NOT_READY);
    put(bytes, 0x10, 0x80000003);
    CHECK(configureHpetComparator(&hpet, 0, 23) == HPET_NOT_READY);
    put(bytes, 0x10, 0x80000001);
    put(bytes, 0x100, 0x8123417c);
    CHECK(configureHpetComparator(&hpet, 0, 23) == HPET_NOT_READY);
    CHECK(get(bytes, 0x100) == 0x8123417c && !hpet.configured);
    put(bytes, 0x100, 0x81234178);
    CHECK(!configureHpetComparator(&hpet, 0, 23));
    CHECK(get(bytes, 0x100) == ((0x81234178u & ~0x7f4eu) | 0x2e02));
    CHECK(hpet.configured == 1 && get(bytes, 0x20) == 1);
    CHECK(configureHpetComparator(&hpet, 0, 2) == HPET_NOT_READY);
    // A shared interrupt can belong to another comparator or a PCI device.
    put(bytes, 0x20, 2);
    CHECK(!hpetComparatorPending(&hpet, 0) && !hpetComparatorPending(&hpet, 1));
    CHECK(!hpetComparatorPending(&hpet, 32) && !hpetComparatorPending(NULL, 0));
    put(bytes, 0x20, 3);
    CHECK(hpetComparatorPending(&hpet, 0) && get(bytes, 0x20) == 3);

    const uint64_t counts[] = {0, UINT64_C(0xfffffff0), UINT64_MAX - 15};
    for (unsigned i = 0; i < 3; ++i) {
        uint64_t now = counts[i], deadline = now + 32;
        put(bytes, 0xf0, now);
        put(bytes, 0xf4, now >> 32);
        CHECK(readHpetCount(&hpet) == now);
        CHECK(!armHpetComparator(&hpet, 0, deadline));
        CHECK(get(bytes, 0x108) == (uint32_t)deadline && get(bytes, 0x10c) == (uint32_t)(deadline >> 32));
        CHECK(get(bytes, 0x100) & 4);
        CHECK(!stopHpetComparator(&hpet, 0) && !(get(bytes, 0x100) & 4));
        CHECK(armHpetComparator(&hpet, 0, now) == 1);
        CHECK(armHpetComparator(&hpet, 0, now - 1) == 1);
        CHECK(!(get(bytes, 0x100) & 4) && readHpetCount(&hpet) == now);
        CHECK(get(bytes, 0x108) == (uint32_t)deadline && get(bytes, 0x10c) == (uint32_t)(deadline >> 32));
    }
    CHECK(get(bytes, 0x10) == 0x80000001 && get(bytes, 0x104) == 0x00800004);
    CHECK(!get(bytes, 0x120) && get(bytes, 0x124) == UINT32_MAX);
    CHECK(stopHpetComparator(&hpet, UINT32_MAX) == HPET_NOT_READY);
    // The last of 32 comparators must use status bit 31 and fit the mapped block.
    put(bytes, 0, 0x1234bf01);
    put(bytes, 0x4e0, 0x20);
    put(bytes, 0x4e4, 0x80000000);
    CHECK(!openHpet(bytes, 0x500, &hpet) && hpet.comparator_count == 32);
    CHECK(!configureHpetComparator(&hpet, 31, 31));
    CHECK(hpet.configured == 0x80000000 && get(bytes, 0x20) == 0x80000000);
    CHECK(hpetComparatorPending(&hpet, 31));
    CHECK(!stopHpetComparator(&hpet, 31));
}

int main(void)
{
    uint8_t bytes[0x500] __attribute__((aligned(1024)));
    run(bytes);
    checkMessages(bytes);
    puts("PASS: HPET register access preserves the clock, comparator isolation and full-width deadlines");
    return 0;
}
