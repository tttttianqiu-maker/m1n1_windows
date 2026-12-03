/* SPDX-License-Identifier: MIT */

#ifndef PMGR_PS_POLICY_H
#define PMGR_PS_POLICY_H

#include <stdint.h>

/*
 * PMGR power-state register: the value pmgr_set_mode() writes. Pure so the
 * host tests can check it; pmgr.c asserts the bit layout.
 *
 * Besides the new target state, clear AUTO_ENABLE and the sticky
 * WAS_CLKGATED / WAS_PWRGATED flags. Upstream m1n1 207c3b66 ("pmgr: clear
 * AUTO_ENABLE, WAS_{CLK,PWR}GATED", Yureka, 2026-05-28, MIT at the time):
 * "We can see Mac OS clearing those bits for some devices early in the boot
 * process." Linux pmgr-pwrstate.c apple_pmgr_ps_set() clears the same three
 * bits on every state change (facts only, GPL-2.0 file not copied).
 */

#define PMGR_PS_POLICY_AUTO_ENABLE  (UINT32_C(1) << 28)
#define PMGR_PS_POLICY_WAS_CLKGATED (UINT32_C(1) << 9)
#define PMGR_PS_POLICY_WAS_PWRGATED (UINT32_C(1) << 8)
#define PMGR_PS_POLICY_TARGET       UINT32_C(0xf)

static inline uint32_t pmgr_ps_set_value(uint32_t reg, uint8_t target_mode)
{
    reg &= ~(PMGR_PS_POLICY_AUTO_ENABLE | PMGR_PS_POLICY_WAS_CLKGATED |
             PMGR_PS_POLICY_WAS_PWRGATED | PMGR_PS_POLICY_TARGET);
    return reg | (target_mode & PMGR_PS_POLICY_TARGET);
}

#endif
