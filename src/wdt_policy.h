/* SPDX-License-Identifier: MIT */

#ifndef WDT_POLICY_H
#define WDT_POLICY_H

#include <stdbool.h>
#include <stdint.h>

/*
 * ADT /arm-io/wdt "wdt-version" 2 and 3 have a second watchdog whose control
 * register is reg[2]; macOS 26 iBoot arms it (upstream m1n1 0e88df7b and
 * ffe667db, MIT at the time). Version 1 / no property: primary only.
 */
static inline bool wdt_version_has_secondary(uint32_t wdt_version)
{
    return wdt_version == 2 || wdt_version == 3;
}

#endif
