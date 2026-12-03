/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>

#include "../src/firmware_version.h"

/* Bounds as in src/firmware.c fw_versions[] */
#define FW_13_3   "iBoot-8422.100.650"
#define FW_15_0B1 "iBoot-11881.0.80.0.2"

static void test_parse(void)
{
    u32 v[IBOOT_VER_COMP];

    firmware_parse_version("mBoot-18000.161.10.701.1", v);
    assert(v[0] == 18000 && v[1] == 161 && v[2] == 10 && v[3] == 701 && v[4] == 1);
    firmware_parse_version("iBoot-11881.1.1", v);
    assert(v[0] == 11881 && v[1] == 1 && v[2] == 1 && v[3] == 0 && v[4] == 0);
    firmware_parse_version(NULL, v);
    assert(!v[0] && !v[4]);
}

static void test_range_edges(void)
{
    /* Equal in all five components used to index past the arrays. */
    u32 a[IBOOT_VER_COMP] = {11881, 0, 80, 0, 2};
    u32 b[IBOOT_VER_COMP] = {11881, 0, 80, 0, 2};
    u32 c[IBOOT_VER_COMP] = {11881, 0, 80, 0, 3};
    u32 lo[IBOOT_VER_COMP] = {0};
    u32 hi[IBOOT_VER_COMP] = {UINT32_MAX};

    assert(firmware_iboot_in_range(a, c, b));   /* this == min: in */
    assert(!firmware_iboot_in_range(lo, a, b)); /* this == max: out (semi-open) */
    assert(firmware_iboot_in_range(lo, hi, c));
    assert(firmware_version_cmp(a, c) < 0 && firmware_version_cmp(c, a) > 0);
    assert(firmware_version_cmp(a, b) == 0);
}

/* display.c: DCP iBoot reconfiguration refused for OS firmware >= 15.0 beta 1 */
static int dcp_iboot_refused(const char *os)
{
    return firmware_version_str_in_range(os, FW_15_0B1, NULL);
}

/* dcp_iboot.c: v13.3 swap_set_layer layout from 13.3 on, including unknown newer ones */
static int layer_v13_3(const char *os)
{
    return firmware_version_str_in_range(os, FW_13_3, NULL);
}

static void test_dcp_policies(void)
{
    assert(!dcp_iboot_refused("iBoot-7459.101.2"));  /* 12.3 */
    assert(!dcp_iboot_refused("iBoot-8422.141.2"));  /* 13.5 */
    assert(!dcp_iboot_refused("iBoot-10151.101.3")); /* 14.4 */
    assert(dcp_iboot_refused(FW_15_0B1));
    assert(dcp_iboot_refused("iBoot-11881.1.1"));    /* 15.0 */
    assert(dcp_iboot_refused("mBoot-18000.161.10")); /* 26.6.2 */
    assert(dcp_iboot_refused("mBoot-99999.1.1"));    /* not in any table yet */
    assert(!dcp_iboot_refused("unknown"));
    assert(!dcp_iboot_refused(NULL));

    assert(!layer_v13_3("iBoot-7459.101.2")); /* 12.3: old layout */
    assert(!layer_v13_3("iBoot-8419.80.7"));  /* 13.2: old layout */
    assert(layer_v13_3(FW_13_3));
    assert(layer_v13_3("iBoot-8422.141.2")); /* 13.5 */
    /* 14.2..14.7 were V_UNKNOWN (0) in the enum and got the 12.3 layout */
    assert(layer_v13_3("iBoot-10151.81.1"));         /* 14.3 */
    assert(layer_v13_3("iBoot-10151.140.19.700.2")); /* 14.7 */
}

static void test_upper_bound(void)
{
    /* firmware_sfw_in_range(V15_0B1, FW_MAX) shape and a bounded range */
    assert(firmware_version_str_in_range("iBoot-11881.61.3", FW_15_0B1, NULL));
    assert(!firmware_version_str_in_range("iBoot-11881.61.3", NULL, FW_15_0B1));
    assert(firmware_version_str_in_range("iBoot-10151.41.12", NULL, FW_15_0B1));
}

int main(void)
{
    test_parse();
    test_range_edges();
    test_dcp_policies();
    test_upper_bound();
    printf("firmware_version_test: OK\n");
    return 0;
}
