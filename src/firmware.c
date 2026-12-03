/* SPDX-License-Identifier: MIT */

#include "firmware.h"
#include "adt.h"
#include "stdint.h"
#include "string.h"
#include "types.h"
#include "utils.h"

#include "libfdt/libfdt.h"
#include "libfdt/libfdt_env.h"

struct fw_version_info os_firmware;
struct fw_version_info system_firmware;

#define bail(...)                                                                                  \
    do {                                                                                           \
        printf(__VA_ARGS__);                                                                       \
        return -1;                                                                                 \
    } while (0)

const struct fw_version_info fw_versions[NUM_FW_VERSIONS] = {
    // clang-format off
    [V_UNKNOWN] = {V_UNKNOWN, "unknown",    {0},            1, "unknown"},
    [V12_1]     = {V12_1,     "12.1",       {12, 1, 0},     3, "iBoot-7429.61.2"},
    [V12_2]     = {V12_2,     "12.2",       {12, 2, 0},     3, "iBoot-7429.81.3"},
    [V12_3]     = {V12_3,     "12.3",       {12, 3, 0},     3, "iBoot-7459.101.2"},
    [V12_3_1]   = {V12_3_1,   "12.3.1",     {12, 3, 1},     3, "iBoot-7459.101.3"},
    [V12_4]     = {V12_4,     "12.4",       {12, 4, 0},     3, "iBoot-7459.121.3"},
    [V12_5]     = {V12_5,     "12.5",       {12, 5, 0},     3, "iBoot-7459.141.1"},
    // Same as 12.5
    // {V12_6, "12.6", {12, 6, 0}, 3, "iBoot-7459.141.1"},
    [V13_0B4]   = {V13_0B4,   "13.0 beta4", {12, 99, 4},    3, "iBoot-8419.0.151.0.1"},
    [V13_0]     = {V13_0,     "13.0",       {13, 0, 0},     3, "iBoot-8419.41.10"},
    [V13_1]     = {V13_1,     "13.1",       {13, 1, 0},     3, "iBoot-8419.60.44"},
    [V13_2]     = {V13_2,     "13.2",       {13, 2, 0},     3, "iBoot-8419.80.7"},
    [V13_3]     = {V13_3,     "13.3",       {13, 3, 0},     3, "iBoot-8422.100.650"},
    [V13_5B4]   = {V13_5B4,   "13.5 beta4", {13, 4, 99, 4}, 4, "iBoot-8422.140.50.0.2"},
    [V13_5]     = {V13_5,     "13.5",       {13, 5, 0},     3, "iBoot-8422.141.2"},
    [V13_6_2]   = {V13_6_2,   "13.6.2",     {13, 6, 2},     3, "iBoot-8422.141.2.700.1"},
    [V14_1_1]   = {V14_1_1,   "14.1.1",     {14, 1, 1},     3, "iBoot-10151.41.12"},
    /*
     * 14.2 .. 27.2: iBoot/mBoot strings as listed by upstream AsahiLinux/m1n1
     * (717054a, 3e354a2: MIT; 27.2 from a5cbbe8, version facts only), which
     * took them from https://theapplewiki.com/wiki/IBoot_(Bootloader)#macOS
     */
    [V14_2]     = {V14_2,     "14.2",       {14, 2, 0},     3, "iBoot-10151.61.4"},
    [V14_3]     = {V14_3,     "14.3",       {14, 3, 0},     3, "iBoot-10151.81.1"},
    [V14_4]     = {V14_4,     "14.4",       {14, 4, 0},     3, "iBoot-10151.101.3"},
    [V14_5]     = {V14_5,     "14.5",       {14, 5, 0},     3, "iBoot-10151.121.1"},
    [V14_6]     = {V14_6,     "14.6",       {14, 6, 0},     3, "iBoot-10151.140.19"},
    [V14_7]     = {V14_7,     "14.7",       {14, 7, 0},     3, "iBoot-10151.140.19.700.2"},
    // Same as 14.7; the Asahi installer's J613/T8122 stub is 14.8.3
    // {V14_8_3, "14.8.3", {14, 8, 3}, 3, "iBoot-10151.140.19.700.2"},
    [V15_0B1]   = {V15_0B1,   "15.0 beta",  {14, 99, 1},    3, "iBoot-11881.0.80.0.2"},
    [V15_0]     = {V15_0,     "15.0",       {15, 0, 0},     3, "iBoot-11881.1.1"},
    [V15_1]     = {V15_1,     "15.1",       {15, 1, 0},     3, "iBoot-11881.41.5"},
    [V15_2]     = {V15_2,     "15.2",       {15, 2, 0},     3, "iBoot-11881.61.3"},
    [V15_3]     = {V15_3,     "15.3",       {15, 3, 0},     3, "iBoot-11881.81.2"},
    [V15_3_1]   = {V15_3_1,   "15.3.1",     {15, 3, 1},     3, "iBoot-11881.81.4"},
    [V15_4]     = {V15_4,     "15.4",       {15, 4, 0},     3, "iBoot-11881.101.1"},
    [V15_5]     = {V15_5,     "15.5",       {15, 5, 0},     3, "iBoot-11881.121.1"},
    [V15_6]     = {V15_6,     "15.6",       {15, 6, 0},     3, "iBoot-11881.140.96"},
    [V26_0]     = {V26_0,     "26.0",       {26, 0, 0},     3, "iBoot-13822.1.2"},
    [V26_1]     = {V26_1,     "26.1",       {26, 1, 0},     3, "iBoot-13822.41.1"},
    [V26_2]     = {V26_2,     "26.2",       {26, 2, 0},     3, "iBoot-13822.61.10"},
    [V26_3]     = {V26_3,     "26.3",       {26, 3, 0},     3, "iBoot-13822.81.10"},
    [V26_4]     = {V26_4,     "26.4",       {26, 4, 0},     3, "mBoot-18000.101.7"},
    [V26_5]     = {V26_5,     "26.5",       {26, 5, 0},     3, "mBoot-18000.120.36"},
    [V26_5_2]   = {V26_5_2,   "26.5.2",     {26, 5, 2},     3, "mBoot-18000.121.3"},
    [V26_6]     = {V26_6,     "26.6",       {26, 6, 0},     3, "mBoot-18000.161.9"},
    [V26_6_2]   = {V26_6_2,   "26.6.2",     {26, 6, 2},     3, "mBoot-18000.161.10"},
    [V26_7]     = {V26_7,     "26.7",       {26, 7, 0},     3, "mBoot-18000.161.10.701.1"},
    [V26_7_1]   = {V26_7_1,   "26.7.1",     {26, 7, 1},     3, "mBoot-18000.161.10.702.1"},
    [V27_0]     = {V27_0,     "27.0",       {27, 0, 0},     3, "mBoot-20457.1.29"},
    [V27_2]     = {V27_2,     "27.2",       {27, 2, 0},     3, "mBoot-20457.41.3"},

    // clang-format on
};

int firmware_set_fdt(void *fdt, int node, const char *prop, const struct fw_version_info *ver)
{
    fdt32_t data[ARRAY_SIZE(ver->num)];

    for (size_t i = 0; i < ver->num_length; i++) {
        data[i] = cpu_to_fdt32(ver->num[i]);
    }

    if (fdt_setprop(fdt, node, prop, data, ver->num_length * sizeof(u32)))
        bail("FDT: couldn't set %s property to firmware info", prop);
    return 0;
}

static void detect_firmware(struct fw_version_info *info, const char *ver)
{
    for (size_t i = 0; i < ARRAY_SIZE(fw_versions); i++) {
        if (!strcmp(fw_versions[i].iboot, ver)) {
            *info = fw_versions[i];
            return;
        }
    }

    *info = fw_versions[V_UNKNOWN];
    info->iboot = ver;
}

static const char *fw_bound(enum fw_version v)
{
    if (v > V_UNKNOWN && v < NUM_FW_VERSIONS)
        return fw_versions[v].iboot;
    return NULL; /* no bound */
}

// Note: semi-open range
bool firmware_sfw_in_range(enum fw_version lower_bound, enum fw_version upper_bound)
{
    return firmware_version_str_in_range(system_firmware.iboot, fw_bound(lower_bound),
                                         fw_bound(upper_bound));
}

// Note: semi-open range
bool firmware_os_in_range(enum fw_version lower_bound, enum fw_version upper_bound)
{
    return firmware_version_str_in_range(os_firmware.iboot, fw_bound(lower_bound),
                                         fw_bound(upper_bound));
}

int firmware_init(void)
{
    int node = adt_path_offset(adt, "/chosen");

    if (node < 0) {
        printf("ADT: no /chosen found\n");
        return -1;
    }

    u32 len;
    const char *p = adt_getprop(adt, node, "firmware-version", &len);
    if (p && len && p[len - 1] == 0) {
        detect_firmware(&os_firmware, p);
        printf("OS FW version: %s (%s)\n", os_firmware.string, os_firmware.iboot);
    } else {
        printf("ADT: failed to find firmware-version\n");
        return -1;
    }

    p = adt_getprop(adt, node, "system-firmware-version", &len);
    if (p && len && p[len - 1] == 0) {
        detect_firmware(&system_firmware, p);
        printf("System FW version: %s (%s)\n", system_firmware.string, system_firmware.iboot);
    } else {
        printf("ADT: failed to find system-firmware-version\n");
        system_firmware.string = "unknown";
        system_firmware.iboot = "unknown";
        return -1;
    }

    return 0;
}
