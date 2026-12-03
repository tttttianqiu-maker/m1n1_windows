/* SPDX-License-Identifier: MIT */

/*
 * Host test for rust/src/adt.rs (built for the host by run_host_tests.sh).
 *
 * The accessors take the tree as their first argument. They used to ignore
 * it and always walk the global boot ADT, so the J313 standalone runtime's
 * adt_setprop(guest_adt, ...) edited the host ADT instead of the guest copy.
 * This test links no global `adt` at all and works on two distinct trees.
 */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Prototypes as in src/adt.h (which needs m1n1's types.h). */
int adt_check_header(const void *adt);
int adt_get_property_count(const void *adt, int offset);
int adt_first_property_offset(const void *adt, int offset);
const void *adt_get_property_by_offset(const void *adt, int offset);
int adt_get_child_count(const void *adt, int offset);
int adt_first_child_offset(const void *adt, int offset);
int adt_next_sibling_offset(const void *adt, int offset);
int adt_subnode_offset(const void *adt, int parentoffset, const char *name);
int adt_path_offset(const void *adt, const char *path);
int adt_path_offset_trace(const void *adt, const char *path, int *offsets);
const char *adt_get_name(const void *adt, int nodeoffset);
const void *adt_get_property(const void *adt, int nodeoffset, const char *name);
const void *adt_getprop_by_offset(const void *adt, int offset, const char **namep, uint32_t *lenp);
const void *adt_getprop(const void *adt, int nodeoffset, const char *name, uint32_t *lenp);
int adt_setprop(void *adt, int nodeoffset, const char *name, void *value, size_t len);
int adt_getprop_copy(const void *adt, int nodeoffset, const char *name, void *out, size_t len);
int adt_get_reg(const void *adt, int *path, const char *prop, int idx, uint64_t *addr,
                uint64_t *size);
bool adt_is_compatible(const void *adt, int nodeoffset, const char *compat);

#define ADT_FOREACH_CHILD(adt, node)                                                               \
    for (int _child_count = adt_get_child_count(adt, node); _child_count; _child_count = 0)        \
        for (node = adt_first_child_offset(adt, node); _child_count--;                             \
             node = adt_next_sibling_offset(adt, node))

enum { NOT_FOUND = -1, BAD_OFFSET = -4, BAD_PATH = -5, BAD_LENGTH = -20 };

/* m1n1 bounds every tree by the boot ADT's devtree_size. */
static uint32_t tree_size;
uint32_t adt_get_size(void);
uint32_t adt_get_size(void)
{
    return tree_size;
}

/* Tiny ADT writer (same format as tests/hv_adt_edit_test.c). */
static _Alignas(16) uint8_t buf[8192];
static uint32_t used;

static void node(uint32_t props, uint32_t children)
{
    memcpy(buf + used, &props, 4);
    memcpy(buf + used + 4, &children, 4);
    used += 8;
}

static void rawprop(const char *name, const void *value, uint32_t len, uint32_t flags)
{
    uint32_t size = len | flags;

    memset(buf + used, 0, 36 + ((len + 3) & ~3u));
    memcpy(buf + used, name, strlen(name));
    memcpy(buf + used + 32, &size, 4);
    memcpy(buf + used + 36, value, len);
    used += 36 + ((len + 3) & ~3u);
}

static void prop(const char *name, const void *value, uint32_t len)
{
    rawprop(name, value, len, 0);
}

static void u32prop(const char *name, uint32_t v)
{
    prop(name, &v, 4);
}

static void sprop(const char *name, const char *value)
{
    prop(name, value, (uint32_t)strlen(value) + 1);
}

static void named(const char *name, uint32_t props, uint32_t children)
{
    node(props + 1, children);
    sprop("name", name);
}

/*
 * /                          #address-cells=2 #size-cells=2
 *   chosen
 *     memory-map             TrustCache, Kernel-mach_header (16 bytes each)
 *   arm-io                   ranges: child 0 -> parent arm_io_base, 4 GiB
 *     uart0                  reg <0x1000 0x4000>, compatible
 *     tmpl                   a template property, then "after"
 *   d1/d2/.../d8             a path deeper than a trace holds (last node)
 */
static uint32_t build(uint8_t *out, uint64_t trust_cache_base, uint64_t arm_io_base)
{
    const uint64_t tc[2] = {trust_cache_base, 0x8000};
    const uint64_t kmh[2] = {0x10000000000ULL, 0};
    const uint32_t ranges[6] = {0, 0, (uint32_t)arm_io_base, (uint32_t)(arm_io_base >> 32), 0, 1};
    const uint32_t reg[4] = {0x1000, 0, 0x4000, 0};
    const uint32_t tmpl[3] = {1, 2, 3};

    used = 0;
    named("device-tree", 2, 3);
    u32prop("#address-cells", 2);
    u32prop("#size-cells", 2);
    {
        named("chosen", 0, 1);
        {
            named("memory-map", 2, 0);
            prop("TrustCache", tc, sizeof(tc));
            prop("Kernel-mach_header", kmh, sizeof(kmh));
        }
        named("arm-io", 3, 2);
        u32prop("#address-cells", 2);
        u32prop("#size-cells", 2);
        prop("ranges", ranges, sizeof(ranges));
        {
            named("uart0", 2, 0);
            prop("reg", reg, sizeof(reg));
            sprop("compatible", "uart-1,samsung");
            named("tmpl", 2, 0);
            rawprop("template", tmpl, sizeof(tmpl), 0x80000000u);
            sprop("after", "ok");
        }
        named("d1", 0, 1);
        named("d2", 0, 1);
        named("d3", 0, 1);
        named("d4", 0, 1);
        named("d5", 0, 1);
        named("d6", 0, 1);
        named("d7", 0, 1);
        named("d8", 0, 0);
    }
    memcpy(out, buf, used);
    return used;
}

static _Alignas(16) uint8_t host_adt[8192];
static _Alignas(16) uint8_t guest_adt[8192];

static void test_two_trees(void)
{
    uint32_t len;
    uint64_t tc[2];
    const uint64_t want_host[2] = {0x10000100000ULL, 0x8000};
    const uint64_t want_guest[2] = {0x20000200000ULL, 0x8000};
    uint64_t guest_tc[2] = {0x800104000ULL, 0x8000};

    uint32_t hsize = build(host_adt, want_host[0], 0x200000000ULL);
    uint32_t gsize = build(guest_adt, want_guest[0], 0x300000000ULL);
    assert(hsize == gsize);
    tree_size = hsize;

    assert(adt_check_header(host_adt) == 0);
    assert(adt_check_header(guest_adt) == 0);
    assert(adt_check_header(NULL) < 0);

    int hmm = adt_path_offset(host_adt, "/chosen/memory-map");
    int gmm = adt_path_offset(guest_adt, "/chosen/memory-map");
    assert(hmm > 0 && hmm == gmm);

    /* Reads come from the tree that was passed. */
    const uint8_t *p = adt_getprop(guest_adt, gmm, "TrustCache", &len);
    assert(p && len == 16);
    assert(p >= guest_adt && p < guest_adt + gsize);
    assert(memcmp(p, want_guest, 16) == 0);
    p = adt_getprop(host_adt, hmm, "TrustCache", &len);
    assert(p >= host_adt && p < host_adt + hsize && memcmp(p, want_host, 16) == 0);
    assert(adt_getprop_copy(guest_adt, gmm, "TrustCache", tc, sizeof(tc)) == 16);
    assert(memcmp(tc, want_guest, 16) == 0);

    /* The J313 runtime's guest memory-map edit: the guest copy changes, the
     * host ADT does not. */
    assert(adt_setprop(guest_adt, gmm, "TrustCache", guest_tc, sizeof(guest_tc)) == 16);
    assert(adt_getprop_copy(guest_adt, gmm, "TrustCache", tc, sizeof(tc)) == 16);
    assert(memcmp(tc, guest_tc, 16) == 0);
    assert(adt_getprop_copy(host_adt, hmm, "TrustCache", tc, sizeof(tc)) == 16);
    assert(memcmp(tc, want_host, 16) == 0);

    /* Exact-length overwrite only. */
    assert(adt_setprop(guest_adt, gmm, "TrustCache", guest_tc, 8) == BAD_LENGTH);
    assert(adt_setprop(guest_adt, gmm, "NoSuchProp", guest_tc, 16) == NOT_FOUND);

    /* The real ADT name is Kernel-mach_header (proxyclient: _ -> -, -- -> _). */
    assert(adt_getprop(guest_adt, gmm, "Kernel-mach_header", NULL));
    assert(!adt_getprop(guest_adt, gmm, "Kernel_mach__header", NULL));

    /* adt_get_reg translates through the given tree's /arm-io ranges. */
    int path[8];
    uint64_t base = 0, size = 0;
    memset(path, 0xff, sizeof(path));
    int uart = adt_path_offset_trace(guest_adt, "/arm-io/uart0", path);
    assert(uart > 0 && path[1] == uart && path[2] == 0);
    assert(adt_get_reg(guest_adt, path, "reg", 0, &base, &size) == 0);
    assert(base == 0x300001000ULL && size == 0x4000);
    assert(adt_path_offset_trace(host_adt, "/arm-io/uart0", path) == uart);
    assert(adt_get_reg(host_adt, path, "reg", 0, &base, &size) == 0);
    assert(base == 0x200001000ULL && size == 0x4000);
    assert(adt_get_reg(host_adt, path, "reg", 1, &base, &size) < 0);

    /* Names, compatibility, subnodes, offsets: all relative to the tree. */
    assert(strcmp(adt_get_name(guest_adt, uart), "uart0") == 0);
    assert((const uint8_t *)adt_get_name(guest_adt, uart) > guest_adt);
    assert(adt_is_compatible(guest_adt, uart, "samsung"));
    assert(!adt_is_compatible(guest_adt, uart, "apple"));
    assert(!adt_is_compatible(guest_adt, gmm, "x")); /* no compatible: false */
    int arm_io = adt_path_offset(guest_adt, "/arm-io");
    assert(adt_subnode_offset(guest_adt, arm_io, "uart0") == uart);
    assert(adt_subnode_offset(guest_adt, arm_io, "nope") == NOT_FOUND);
    assert(adt_path_offset(guest_adt, "/arm-io/nope") == NOT_FOUND);
    assert(adt_get_child_count(guest_adt, arm_io) == 2);
    assert(adt_get_property_count(guest_adt, uart) == 3);
    int first = adt_first_property_offset(guest_adt, uart);
    const char *pname = NULL;
    assert(adt_getprop_by_offset(guest_adt, first, &pname, &len) && strcmp(pname, "name") == 0);
    assert(len == 6);
    assert(adt_get_property_by_offset(guest_adt, first) == guest_adt + first);
    assert(adt_get_property(guest_adt, uart, "reg") != NULL);
}

static void test_bounds_and_errors(void)
{
    uint64_t small[1] = {0x1111};
    uint8_t guard[24];
    uint32_t len;
    int path[8];

    tree_size = build(guest_adt, 0x1000, 0x200000000ULL);
    int gmm = adt_path_offset(guest_adt, "/chosen/memory-map");

    /* adt_getprop_copy() with a buffer smaller than the property: error and
     * nothing written (it used to copy all 16 bytes first). */
    memset(guard, 0xa5, sizeof(guard));
    assert(adt_getprop_copy(guest_adt, gmm, "TrustCache", guard, 8) == BAD_LENGTH);
    for (size_t i = 0; i < sizeof(guard); i++)
        assert(guard[i] == 0xa5);
    assert(adt_getprop_copy(guest_adt, gmm, "TrustCache", small, sizeof(small)) == BAD_LENGTH);
    assert(small[0] == 0x1111);

    /* Error codes passed back in as offsets. */
    assert(adt_getprop(guest_adt, -1, "name", NULL) == NULL);
    assert(adt_get_child_count(guest_adt, BAD_OFFSET) == 0);
    assert(adt_get_property_count(guest_adt, NOT_FOUND) == 0);
    assert(adt_first_child_offset(guest_adt, -1) < 0);
    assert(adt_get_name(guest_adt, -1) == NULL);
    assert(!adt_is_compatible(guest_adt, -1, "x"));
    assert(adt_getprop(guest_adt, (int)tree_size + 64, "name", NULL) == NULL);
    assert(adt_getprop(NULL, 0, "name", NULL) == NULL);

    /* Walking every child (ADT_FOREACH_CHILD calls next_sibling on the last
     * child, here the last node of the tree) must not crash. */
    int deepest = adt_path_offset(guest_adt, "/d1/d2/d3/d4/d5/d6/d7");
    assert(deepest > 0);
    int child = deepest, seen = 0;
    ADT_FOREACH_CHILD(guest_adt, child)
    {
        assert(strcmp(adt_get_name(guest_adt, child), "d8") == 0);
        seen++;
    }
    assert(seen == 1);
    assert(child < 0); /* nothing follows the last node */

    /* A path deeper than the trace buffer is an error, not a panic. */
    assert(adt_path_offset(guest_adt, "/d1/d2/d3/d4/d5/d6/d7/d8") > 0);
    assert(adt_path_offset_trace(guest_adt, "/d1/d2/d3/d4/d5/d6/d7/d8", path) == BAD_PATH);
    assert(adt_path_offset_trace(guest_adt, "/d1/d2/d3/d4/d5/d6/d7", path) == deepest);
    assert(path[7] == 0);

    /* Template flag (bit 31) is not part of the length (proxyclient adt.py). */
    int tmpl = adt_path_offset(guest_adt, "/arm-io/tmpl");
    assert(tmpl > 0);
    assert(adt_getprop(guest_adt, tmpl, "template", &len) && len == 12);
    const char *after = adt_getprop(guest_adt, tmpl, "after", &len);
    assert(after && strcmp(after, "ok") == 0);
    assert(adt_path_offset(guest_adt, "/d1") > 0);

    /* Nothing past the tree's end is read: a value that runs off the end. */
    uint32_t full = tree_size;
    const uint8_t *tc = adt_getprop(guest_adt, gmm, "TrustCache", NULL);
    tree_size = (uint32_t)(tc - guest_adt) + 8;
    assert(adt_getprop(guest_adt, gmm, "TrustCache", NULL) == NULL);
    tree_size = full;
}

int main(void)
{
    test_two_trees();
    test_bounds_and_errors();
    printf("adt_rust_test: ok\n");
    return 0;
}
