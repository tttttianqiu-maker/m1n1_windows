/* SPDX-License-Identifier: MIT */

#include "display_facts.h"

#ifdef DISPLAY_FACTS_HOST_TEST
#include <string.h>
#else
#include "string.h"
#endif

/*
 * T8122 DCP images (iop-dcp-nub "uuid"), as pinned by aurora-silicon/aura 416c096b
 * src/kboot_display_handoff.c (DCP8_UUID, dcp_fws_t8122[], dcp_soc_j613_25g83). The 14.x
 * image is what iBoot loads for a 14.7 / 14.8.3 stub (both report iBoot-10151.140.19.700.2,
 * aura src/firmware.c); the Asahi installer's J613 stub is 14.8.3.
 */
static const struct display_dcp_image dcp_images[] = {
    {"90F849E1-B422-367E-B389-50246F8DEC47", "14.7/14.8.3", true},
    {"C042E95C-B9D8-3F0E-94B3-582A08AA6FDD", "26.6.2 (25G83)", false},
    {"93FA4B31-BB97-3B2A-8673-49EA489EE9C1", "27.2", false},
};

const struct display_dcp_image *display_dcp_image_lookup(const char *uuid, u32 len)
{
    if (!uuid || !len)
        return NULL;
    for (size_t i = 0; i < sizeof(dcp_images) / sizeof(dcp_images[0]); i++) {
        size_t n = strlen(dcp_images[i].uuid);
        /* the ADT string with its NUL, or the bare 36 characters */
        if ((len == n + 1 && !uuid[n]) || len == n)
            if (!memcmp(uuid, dcp_images[i].uuid, n))
                return &dcp_images[i];
    }
    return NULL;
}

bool display_seg_name(const char *names, u32 names_len, u32 idx, char *out, u32 out_len)
{
    u32 i = 0;

    if (!names || !out || !out_len)
        return false;
    out[0] = 0;
    for (; idx; idx--) {
        while (i < names_len && names[i] && names[i] != ';')
            i++;
        if (i >= names_len || names[i] != ';')
            return false;
        i++;
    }
    if (i >= names_len)
        return false;

    u32 n = 0;
    while (i + n < names_len && names[i + n] && names[i + n] != ';')
        n++;
    if (n >= out_len)
        n = out_len - 1;
    memcpy(out, names + i, n);
    out[n] = 0;
    return true;
}

int display_find_oslog(const struct display_seg *segs, u32 count, const char *names, u32 names_len)
{
    int found = -1;
    char name[16];

    if (!segs)
        return -1;
    for (u32 i = 0; i < count; i++) {
        bool named =
            display_seg_name(names, names_len, i, name, sizeof(name)) && !strcmp(name, "__OS_LOG");
        bool flagged = segs[i].flags == DISPLAY_SEG_FLAGS_OSLOG;

        if (!named && !flagged)
            continue;
        if (named != flagged || found >= 0)
            return -2;
        found = (int)i;
    }
    return found;
}

static bool inside(u64 base, u64 end, u64 lo, u64 hi)
{
    return base >= lo && end <= hi;
}

enum display_region display_region_classify(const struct display_ram_layout *l, u64 base, u64 size)
{
    if (!l || !size || base + size < base)
        return DISPLAY_REGION_BAD;
    if (!(l->dram_base <= l->m1n1_base && l->m1n1_base <= l->guest_base &&
          l->guest_base <= l->guest_end && l->guest_end <= l->dram_end))
        return DISPLAY_REGION_BAD;

    u64 end = base + size;

    if (end <= l->dram_base || base >= l->dram_end)
        return DISPLAY_REGION_OUTSIDE_DRAM;
    if (inside(base, end, l->dram_base, l->m1n1_base))
        return DISPLAY_REGION_BELOW_M1N1;
    if (inside(base, end, l->m1n1_base, l->guest_base))
        return DISPLAY_REGION_M1N1;
    if (inside(base, end, l->guest_base, l->guest_end))
        return DISPLAY_REGION_GUEST;
    if (inside(base, end, l->guest_end, l->dram_end))
        return DISPLAY_REGION_ABOVE_GUEST;
    return DISPLAY_REGION_SPANS;
}

const char *display_region_name(enum display_region r)
{
    switch (r) {
        case DISPLAY_REGION_OUTSIDE_DRAM:
            return "outside DRAM";
        case DISPLAY_REGION_BELOW_M1N1:
            return "DRAM below m1n1 (iBoot's)";
        case DISPLAY_REGION_M1N1:
            return "m1n1 image/heap";
        case DISPLAY_REGION_GUEST:
            return "GUEST RAM (Windows may allocate it)";
        case DISPLAY_REGION_ABOVE_GUEST:
            return "DRAM above the guest";
        case DISPLAY_REGION_SPANS:
            return "SPANS a border";
        case DISPLAY_REGION_BAD:
        default:
            return "bad range";
    }
}

u32 display_notch_safe_height(u32 width, u32 height)
{
    if (!width || !height || width > 0xffff || height > 0xffff)
        return height;

    u64 hfrac = (u64)height * 16 / width;
    u64 safe = (u64)width * hfrac / 16;

    if (!safe || safe >= height)
        return height;
    return (u32)safe;
}

#define DART_DVA_BITS  36
#define DART_L1_SHIFT  25
#define DART_L2_SHIFT  14
#define DART_INDEX     0x7ffu
#define DART_PTE_VALID 1ull

static u64 ttbr_table(u32 ttbr)
{
    /* TTBR bits 29:2 = table address >> 14 */
    return (u64)((ttbr >> 2) & 0x0fffffffu) << 14;
}

static u64 pte_address(u64 pte)
{
    /* PTE bits 39:10 = address >> 14 */
    return ((pte >> 10) & 0x3fffffffull) << 14;
}

enum display_dart_walk display_dart_t8110_translate(u32 ttbr, u64 dva, display_read64_fn rd,
                                                    void *ctx, u64 *pa)
{
    u64 l1e, l2e;

    if (!(ttbr & 1u) || !ttbr_table(ttbr) || !rd)
        return DISPLAY_DART_NO_TTBR;

    dva &= (1ull << DART_DVA_BITS) - 1; /* the DARTs' 1 TiB alias form carries bit 40 */
    u64 l1 = ttbr_table(ttbr) + 8 * ((dva >> DART_L1_SHIFT) & DART_INDEX);
    if (!rd(ctx, l1, &l1e))
        return DISPLAY_DART_FAULT;
    if (!(l1e & DART_PTE_VALID) || !pte_address(l1e))
        return DISPLAY_DART_NO_L1;

    u64 l2 = pte_address(l1e) + 8 * ((dva >> DART_L2_SHIFT) & DART_INDEX);
    if (!rd(ctx, l2, &l2e))
        return DISPLAY_DART_FAULT;
    if (!(l2e & DART_PTE_VALID) || !pte_address(l2e))
        return DISPLAY_DART_NO_L2;

    if (pa)
        *pa = pte_address(l2e) + (dva & (DISPLAY_PAGE - 1));
    return DISPLAY_DART_MAPPED;
}
