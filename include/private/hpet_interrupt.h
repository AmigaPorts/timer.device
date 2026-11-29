/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <exec/types.h>
struct Library;
struct Interrupt;
struct Hpet;

// Caller holds Disable and retains both dependencies. Choose a hardware-supported
// comparator route excluding firmware-described ISA inputs. Claim via the public
// interrupt API before enabling the comparator; failures publish no output.
LONG acquireHpetInterrupt(APTR DeviceTreeBase, struct Library* InterruptBase, struct Hpet* hpet,
    struct Interrupt* server, ULONG* comparator, ULONG* irq);
