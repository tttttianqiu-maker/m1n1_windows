/* SPDX-License-Identifier: MIT */

#ifndef __FIRMWARE_H__
#define __FIRMWARE_H__

#include "firmware_version.h"
#include "types.h"

/* macOS */
enum fw_version {
    V_UNKNOWN = 0,
    V12_1,
    V12_2,
    V12_3,
    V12_3_1,
    V12_4,
    V12_5,
    // V12_6,
    V13_0B4,
    V13_0,
    V13_1,
    V13_2,
    V13_3,
    V13_5B4,
    V13_5,
    V13_6_2,
    V14_1_1,
    V14_2,
    V14_3,
    V14_4,
    V14_5,
    V14_6,
    V14_7,
    V15_0B1,
    V15_0,
    V15_1,
    V15_2,
    V15_3,
    V15_3_1,
    V15_4,
    V15_5,
    V15_6,
    V26_0,
    V26_1,
    V26_2,
    V26_3,
    V26_4,
    V26_5,
    V26_5_2,
    V26_6,
    V26_6_2,
    V26_7,
    V26_7_1,
    V27_0,
    V27_2,
    NUM_FW_VERSIONS,
};

#define FW_MIN V_UNKNOWN
#define FW_MAX V_UNKNOWN

#define OS_VER_COMP 4

struct fw_version_info {
    enum fw_version version;
    const char *string;
    u32 num[OS_VER_COMP];
    size_t num_length;
    const char *iboot;
};

extern struct fw_version_info os_firmware;
extern struct fw_version_info system_firmware;
extern const struct fw_version_info fw_versions[NUM_FW_VERSIONS];

int firmware_init(void);
int firmware_set_fdt(void *fdt, int node, const char *prop, const struct fw_version_info *ver);
/*
 * Semi-open ranges on the iBoot/mBoot version of the system firmware (sfw) or
 * the OS (stub) firmware. V_UNKNOWN as a bound means "no bound", so
 * firmware_os_in_range(V15_0B1, V_UNKNOWN) is also true for a stub newer than
 * anything in fw_versions[] (os_firmware.version == V_UNKNOWN). Compare on
 * these rather than on the enum: an unknown version is 0 in the enum.
 */
bool firmware_sfw_in_range(enum fw_version lower_bound, enum fw_version upper_bound);
bool firmware_os_in_range(enum fw_version lower_bound, enum fw_version upper_bound);

#endif
