/* SPDX-License-Identifier: MIT */

#ifndef CPUFREQ_STATE_H
#define CPUFREQ_STATE_H

#include <stdbool.h>
#include <stdint.h>

bool cpufreq_pstate_supported(uint32_t soc_id);
uint32_t cpufreq_decode_pstate(uint32_t soc_id, uint64_t value);
/*
 * Whether cluster init sets the APSC snooze bit (BIT(40) at cluster + 0x200f8)
 * after the unknown 0x440f8 write. Upstream m1n1 does it for M1/M2-era SoCs
 * only; for T8122 it writes 0x440f8 alone (59dd4575).
 */
bool cpufreq_init_sets_apsc_snooze(uint32_t soc_id);

#endif
