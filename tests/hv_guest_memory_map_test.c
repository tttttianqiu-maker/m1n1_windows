/* SPDX-License-Identifier: MIT */

/*
 * J313 standalone runtime: /chosen/memory-map of the guest ADT copy
 * (src/hv_guest_memory_map.c on the host build of rust/src/adt.rs).
 *
 * Regressions: the edits landed in the host ADT (adt.rs ignored the tree
 * argument), and the kernel header entry was looked up as proxyclient's
 * attribute spelling "Kernel_mach__header" instead of "Kernel-mach_header",
 * so it was never rewritten.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/hv_guest_memory_map.h"

const void *adt_getprop(const void *adt, int nodeoffset, const char *name, uint32_t *lenp);
int adt_path_offset(const void *adt, const char *path);

static uint32_t tree_size;
uint32_t adt_get_size(void);
uint32_t adt_get_size(void)
{
    return tree_size;
}

static _Alignas(16) uint8_t buf[4096];
static uint32_t used;

static void prop(const char *name, const void *value, uint32_t len)
{
    memset(buf + used, 0, 36 + ((len + 3) & ~3u));
    memcpy(buf + used, name, strlen(name));
    memcpy(buf + used + 32, &len, 4);
    memcpy(buf + used + 36, value, len);
    used += 36 + ((len + 3) & ~3u);
}

static void named(const char *name, uint32_t props, uint32_t children)
{
    uint32_t count = props + 1;

    memcpy(buf + used, &count, 4);
    memcpy(buf + used + 4, &children, 4);
    used += 8;
    prop("name", name, (uint32_t)strlen(name) + 1);
}

enum { WITH_PREOSLOG = 1, WITH_KERNEL_HEADER = 2, WITHOUT_SEPFW = 4, OLD_NAME = 8 };

static const uint64_t host_region[2] = {0x10000abc000ULL, 0x4000};

static uint32_t build(uint8_t *out, unsigned flags)
{
    uint32_t props = 3 + !(flags & WITHOUT_SEPFW) + !!(flags & WITH_PREOSLOG) +
                     !!(flags & (WITH_KERNEL_HEADER | OLD_NAME));

    used = 0;
    named("device-tree", 0, 1);
    named("chosen", 0, 1);
    named("memory-map", props, 0);
    prop("TrustCache", host_region, sizeof(host_region));
    if (!(flags & WITHOUT_SEPFW))
        prop("SEPFW", host_region, sizeof(host_region));
    prop("DeviceTree", host_region, sizeof(host_region));
    prop("BootArgs", host_region, sizeof(host_region));
    if (flags & WITH_PREOSLOG)
        prop("preoslog", host_region, sizeof(host_region));
    if (flags & WITH_KERNEL_HEADER)
        prop("Kernel-mach_header", host_region, sizeof(host_region));
    else if (flags & OLD_NAME)
        prop("Kernel_mach__header", host_region, sizeof(host_region));
    memcpy(out, buf, used);
    return used;
}

static _Alignas(16) uint8_t host_adt[4096];
static _Alignas(16) uint8_t guest_adt[4096];

static const struct hv_guest_memory_map map = {
    .trust_cache = {0x10010004000ULL, 0x8000},
    .sepfw = {0x1001000c000ULL, 0x200000},
    .device_tree = {0x10010000000ULL, 0x60000},
    .boot_args = {0x1001020c000ULL, 0x4000},
    .preoslog = {0x10010210000ULL, 0x1000},
    .kernel_header = {0x10010060000ULL, 0},
};

static void region(const uint8_t *tree, const char *name, uint64_t out[2])
{
    uint32_t len = 0;
    const void *p = adt_getprop(tree, adt_path_offset(tree, "/chosen/memory-map"), name, &len);

    assert(p && len == 16);
    memcpy(out, p, 16);
}

static void expect(const uint8_t *tree, const char *name, const uint64_t want[2])
{
    uint64_t got[2];

    region(tree, name, got);
    assert(got[0] == want[0] && got[1] == want[1]);
}

int main(void)
{
    /* Full map: every entry of the guest copy is rewritten, the host ADT
     * (a distinct tree of the same size) is untouched. */
    tree_size = build(host_adt, WITH_PREOSLOG | WITH_KERNEL_HEADER);
    assert(build(guest_adt, WITH_PREOSLOG | WITH_KERNEL_HEADER) == tree_size);
    assert(hv_guest_memory_map_apply(guest_adt, &map));
    expect(guest_adt, "TrustCache", map.trust_cache);
    expect(guest_adt, "SEPFW", map.sepfw);
    expect(guest_adt, "DeviceTree", map.device_tree);
    expect(guest_adt, "BootArgs", map.boot_args);
    expect(guest_adt, "preoslog", map.preoslog);
    expect(guest_adt, HV_ADT_PROP_KERNEL_HEADER, map.kernel_header);
    assert(strcmp(HV_ADT_PROP_KERNEL_HEADER, "Kernel-mach_header") == 0);
    const char *names[] = {"TrustCache", "SEPFW", "DeviceTree", "BootArgs", "preoslog",
                           "Kernel-mach_header"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        expect(host_adt, names[i], host_region);

    /* No preoslog on the host and no kernel header: both left alone. */
    tree_size = build(guest_adt, 0);
    struct hv_guest_memory_map no_log = map;
    no_log.preoslog[1] = 0;
    assert(hv_guest_memory_map_apply(guest_adt, &no_log));
    assert(!adt_getprop(guest_adt, adt_path_offset(guest_adt, "/chosen/memory-map"), "preoslog",
                        NULL));
    expect(guest_adt, "TrustCache", map.trust_cache);

    /* proxyclient's attribute spelling is not a property name. */
    tree_size = build(guest_adt, OLD_NAME);
    assert(hv_guest_memory_map_apply(guest_adt, &no_log));
    expect(guest_adt, "Kernel_mach__header", host_region);

    /* A required entry missing fails the stage. */
    tree_size = build(guest_adt, WITHOUT_SEPFW);
    assert(!hv_guest_memory_map_apply(guest_adt, &no_log));
    assert(!hv_guest_memory_map_apply(NULL, &no_log));

    printf("hv_guest_memory_map_test: ok\n");
    return 0;
}
