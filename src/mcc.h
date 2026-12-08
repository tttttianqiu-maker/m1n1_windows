/* SPDX-License-Identifier: MIT */

#ifndef MCC_H
#define MCC_H

#include "types.h"

struct mcc_carveout {
    u64 base;
    u64 size;
};

extern size_t mcc_carveout_count;
extern struct mcc_carveout mcc_carveouts[];

int mcc_init(void);
int mcc_unmap_carveouts(void);
int mcc_enable_cache(void);

/* Read-only T8122 memory diagnostics (AMCC RO region, live coprocessor logs). */
void mcc_report(void);
/* Print the ADT carveout/memory-map entries that hold @pa (SError dumps). */
void mcc_name_address(u64 pa);

#endif
