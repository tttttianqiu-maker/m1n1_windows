/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/display_facts.h"

static void test_image_lookup(void)
{
    static const char adt14[] = "90F849E1-B422-367E-B389-50246F8DEC47";
    const struct display_dcp_image *img = display_dcp_image_lookup(adt14, sizeof(adt14));

    assert(img && img->iboot_epic && !strcmp(img->os, "14.7/14.8.3"));
    assert(display_dcp_image_lookup(adt14, sizeof(adt14) - 1) == img); /* without the NUL */
    img = display_dcp_image_lookup("C042E95C-B9D8-3F0E-94B3-582A08AA6FDD", 37);
    assert(img && !img->iboot_epic);
    img = display_dcp_image_lookup("93FA4B31-BB97-3B2A-8673-49EA489EE9C1", 37);
    assert(img && !img->iboot_epic);
    assert(!display_dcp_image_lookup("DDF38191-93B3-324A-BC8F-643006F5AC82", 37)); /* T6030 */
    assert(!display_dcp_image_lookup(adt14, 10));
    assert(!display_dcp_image_lookup(NULL, 37));
    /* a NUL inside the string does not pass for the 37-byte form */
    char bad[37];
    memcpy(bad, adt14, sizeof(bad));
    bad[36] = 'x';
    assert(!display_dcp_image_lookup(bad, sizeof(bad)));
}

static void test_seg_names(void)
{
    static const char names[] = "__TEXT;__DATA;__OS_LOG;__HEAP";
    char out[16];

    assert(display_seg_name(names, sizeof(names), 0, out, sizeof(out)) && !strcmp(out, "__TEXT"));
    assert(display_seg_name(names, sizeof(names), 2, out, sizeof(out)) &&
           !strcmp(out, "__OS_LOG"));
    assert(display_seg_name(names, sizeof(names), 3, out, sizeof(out)) && !strcmp(out, "__HEAP"));
    assert(!display_seg_name(names, sizeof(names), 4, out, sizeof(out)) && !out[0]);
    /* not NUL-terminated, cut short, tiny output */
    assert(display_seg_name(names, 9, 1, out, sizeof(out)) && !strcmp(out, "__"));
    assert(display_seg_name(names, sizeof(names), 0, out, 4) && !strcmp(out, "__T"));
    assert(!display_seg_name(NULL, 4, 0, out, sizeof(out)));
}

static void test_find_oslog(void)
{
    static const char names[] = "__TEXT;__DATA;__OS_LOG;__HEAP";
    struct display_seg segs[4] = {
        {.flags = 1}, {.flags = 0}, {.flags = DISPLAY_SEG_FLAGS_OSLOG}, {.flags = 2}};

    assert(display_find_oslog(segs, 4, names, sizeof(names)) == 2);
    assert(display_find_oslog(segs, 2, names, sizeof(names)) == -1);
    segs[2].flags = 0; /* named __OS_LOG but not flagged */
    assert(display_find_oslog(segs, 4, names, sizeof(names)) == -2);
    segs[2].flags = DISPLAY_SEG_FLAGS_OSLOG;
    segs[3].flags = DISPLAY_SEG_FLAGS_OSLOG; /* flagged, other name */
    assert(display_find_oslog(segs, 4, names, sizeof(names)) == -2);
}

static void test_classify(void)
{
    /* The J613 assisted layout: DRAM 0x100_0000_0000 + 16 GiB, guest from 0x100_5000_0000 */
    struct display_ram_layout l = {
        .dram_base = 0x10000000000ull,
        .dram_end = 0x10400000000ull,
        .m1n1_base = 0x10010000000ull,
        .guest_base = 0x10050000000ull,
        .guest_end = 0x103c0000000ull,
    };

    assert(display_region_classify(&l, 0x10000004000ull, 0x4000) == DISPLAY_REGION_BELOW_M1N1);
    assert(display_region_classify(&l, 0x10010010000ull, 0x8000) == DISPLAY_REGION_M1N1);
    assert(display_region_classify(&l, 0x10050000000ull, 0x4000) == DISPLAY_REGION_GUEST);
    assert(display_region_classify(&l, 0x103bfffc000ull, 0x4000) == DISPLAY_REGION_GUEST);
    assert(display_region_classify(&l, 0x103c0000000ull, 0x4000) == DISPLAY_REGION_ABOVE_GUEST);
    assert(display_region_classify(&l, 0x1004fffc000ull, 0x8000) == DISPLAY_REGION_SPANS);
    assert(display_region_classify(&l, 0x800000000ull, 0x4000) == DISPLAY_REGION_OUTSIDE_DRAM);
    assert(display_region_classify(&l, 0x10400000000ull, 0x4000) == DISPLAY_REGION_OUTSIDE_DRAM);
    assert(display_region_classify(&l, 0x10050000000ull, 0) == DISPLAY_REGION_BAD);
    assert(display_region_classify(&l, UINT64_MAX - 0x1000, 0x4000) == DISPLAY_REGION_BAD);
    l.guest_base = l.guest_end + 1; /* inconsistent */
    assert(display_region_classify(&l, 0x10050000000ull, 0x4000) == DISPLAY_REGION_BAD);
    assert(display_region_classify(NULL, 0x10050000000ull, 0x4000) == DISPLAY_REGION_BAD);
    for (int r = DISPLAY_REGION_OUTSIDE_DRAM; r <= DISPLAY_REGION_BAD + 1; r++)
        assert(display_region_name((enum display_region)r)[0]);
}

static void test_notch(void)
{
    assert(display_notch_safe_height(2560, 1664) == 1600); /* J613: 64 rows under the notch */
    assert(display_notch_safe_height(2560, 1600) == 1600); /* already 16:10 */
    assert(display_notch_safe_height(3024, 1964) == 1890); /* 14" MBP, upstream m1n1's case */
    assert(display_notch_safe_height(0, 1664) == 1664);
    assert(display_notch_safe_height(2560, 0) == 0);
    assert(display_notch_safe_height(100, 5) == 5); /* 16:0 is no answer */
}

/* A sparse fake memory for the DART walk */
struct mem {
    uint64_t pa[8], val[8];
    int n;
    uint64_t fault_pa;
};

static bool rd(void *ctx, uint64_t pa, uint64_t *val)
{
    struct mem *m = ctx;
    if (pa == m->fault_pa)
        return false;
    *val = 0;
    for (int i = 0; i < m->n; i++)
        if (m->pa[i] == pa)
            *val = m->val[i];
    return true;
}

static void put(struct mem *m, uint64_t pa, uint64_t val)
{
    m->pa[m->n] = pa;
    m->val[m->n++] = val;
}

static void test_dart_walk(void)
{
    const uint64_t l1 = 0x10012340000ull, l2 = 0x10012344000ull, page = 0x10088888000ull;
    const uint64_t dva = 0x10000000000ull | (3ull << 25) | (5ull << 14) | 0x123;
    uint32_t ttbr = (uint32_t)(((l1 >> 14) << 2) | 1);
    struct mem m = {.fault_pa = 1};
    uint64_t pa = 0;

    put(&m, l1 + 8 * 3, ((l2 >> 14) << 10) | 3);   /* valid L1 entry */
    put(&m, l2 + 8 * 5, ((page >> 14) << 10) | 1); /* valid L2 entry */
    assert(display_dart_t8110_translate(ttbr, dva, rd, &m, &pa) == DISPLAY_DART_MAPPED);
    assert(pa == page + 0x123);
    /* the same DVA without the 1 TiB alias bit */
    assert(display_dart_t8110_translate(ttbr, dva & ((1ull << 36) - 1), rd, &m, &pa) ==
           DISPLAY_DART_MAPPED);
    assert(display_dart_t8110_translate(ttbr, dva + DISPLAY_PAGE, rd, &m, &pa) ==
           DISPLAY_DART_NO_L2);
    assert(display_dart_t8110_translate(ttbr, dva + (1ull << 25), rd, &m, &pa) ==
           DISPLAY_DART_NO_L1);
    assert(display_dart_t8110_translate(ttbr & ~1u, dva, rd, &m, &pa) == DISPLAY_DART_NO_TTBR);
    assert(display_dart_t8110_translate(1, dva, rd, &m, &pa) == DISPLAY_DART_NO_TTBR);
    m.fault_pa = l2 + 8 * 5;
    assert(display_dart_t8110_translate(ttbr, dva, rd, &m, &pa) == DISPLAY_DART_FAULT);
    m.fault_pa = l1 + 8 * 3;
    assert(display_dart_t8110_translate(ttbr, dva, rd, &m, &pa) == DISPLAY_DART_FAULT);
}

int main(void)
{
    test_image_lookup();
    test_seg_names();
    test_find_oslog();
    test_classify();
    test_notch();
    test_dart_walk();
    printf("display_facts_test: OK\n");
    return 0;
}
