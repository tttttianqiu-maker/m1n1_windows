/* SPDX-License-Identifier: MIT */

#include "firmware_version.h"

#ifdef FIRMWARE_VERSION_HOST_TEST
#include <stdlib.h>
#include <string.h>
#else
#include "string.h"
#endif

void firmware_parse_version(const char *s, u32 *out)
{
    memset(out, 0, sizeof(*out) * IBOOT_VER_COMP);
    if (!s)
        return;

    for (int i = 0; i < IBOOT_VER_COMP; i++) {
        while (*s && !(*s >= '0' && *s <= '9'))
            s++;
        if (!*s)
            break;
        out[i] = atol(s);
        while (*s >= '0' && *s <= '9')
            s++;
    }
}

int firmware_version_cmp(const u32 a[IBOOT_VER_COMP], const u32 b[IBOOT_VER_COMP])
{
    for (int i = 0; i < IBOOT_VER_COMP; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

/*
 * The previous loop-and-index form read one element past the arrays when
 * `this` was equal to `min` or `max` in every component.
 */
bool firmware_iboot_in_range(u32 min[IBOOT_VER_COMP], u32 max[IBOOT_VER_COMP],
                             u32 this[IBOOT_VER_COMP])
{
    return firmware_version_cmp(this, min) >= 0 && firmware_version_cmp(this, max) < 0;
}

static bool has_digit(const char *s)
{
    for (; s && *s; s++)
        if (*s >= '0' && *s <= '9')
            return true;
    return false;
}

bool firmware_version_str_in_range(const char *version, const char *lower, const char *upper)
{
    u32 this[IBOOT_VER_COMP], bound[IBOOT_VER_COMP];

    if (!has_digit(version))
        return false;
    firmware_parse_version(version, this);

    if (lower) {
        firmware_parse_version(lower, bound);
        if (firmware_version_cmp(this, bound) < 0)
            return false;
    }
    if (upper) {
        firmware_parse_version(upper, bound);
        if (firmware_version_cmp(this, bound) >= 0)
            return false;
    }
    return true;
}
