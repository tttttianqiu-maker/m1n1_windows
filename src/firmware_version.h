/* SPDX-License-Identifier: MIT */

#ifndef FIRMWARE_VERSION_H
#define FIRMWARE_VERSION_H

/*
 * iBoot/mBoot version strings ("iBoot-11881.1.1", "mBoot-18000.161.10") as
 * numeric tuples, compared component by component. No ADT/FDT dependencies,
 * so the logic runs in the host tests.
 */

#ifdef FIRMWARE_VERSION_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
#else
#include "types.h"
#endif

#define IBOOT_VER_COMP 5

/* Missing components are 0; s == NULL gives all zeros. */
void firmware_parse_version(const char *s, u32 *out);

/* <0, 0, >0 like strcmp, over all IBOOT_VER_COMP components. */
int firmware_version_cmp(const u32 a[IBOOT_VER_COMP], const u32 b[IBOOT_VER_COMP]);

/* Semi-open range: min <= this < max. */
bool firmware_iboot_in_range(u32 min[IBOOT_VER_COMP], u32 max[IBOOT_VER_COMP],
                             u32 this[IBOOT_VER_COMP]);

/*
 * Semi-open range on version strings. lower == NULL: no lower bound;
 * upper == NULL: no upper bound. A NULL or "unknown" (digit-free) version
 * is never in range.
 */
bool firmware_version_str_in_range(const char *version, const char *lower, const char *upper);

#endif
