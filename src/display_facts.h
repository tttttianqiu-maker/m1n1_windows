/* SPDX-License-Identifier: MIT */
#ifndef DISPLAY_FACTS_H
#define DISPLAY_FACTS_H

#ifdef DISPLAY_FACTS_HOST_TEST
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
#else
#include "types.h"
#endif

/*
 * J613 internal display and GPU facts: the pure part of `j613 display probe`
 * (hv_display.c does the ADT reads, the guarded MMIO and the logging), host-tested in
 * tests/display_facts_test.c. Nothing here touches hardware.
 *
 * Sources (facts only, own code; docs/J613-GLASS-R3-display.md):
 *  - aurora-silicon/aura 416c096b src/kboot_display_handoff.c (MIT AND GPL-2.0-only):
 *    the DCP images iBoot loads and leaves running on T8122 (iop-dcp-nub "uuid"), the
 *    iop-dcp-nub "segment-ranges" entry layout and ';'-separated "segment-names", the
 *    __OS_LOG segment (flags 0xa, remap == phys, a buffer the running DCP keeps writing
 *    in RAM that is otherwise handed to the OS), the T8110 DART stream registers
 *    (PROTECT 0x200 bit 0, TCR 0x1000 + 4 * sid, TTBR 0x1400 + 4 * sid) and the
 *    two-level 16 KiB page tables (2048 x 32 MiB L1, 2048 x 16 KiB L2, PTE bit 0 valid,
 *    address bits 39:10 in units of 16 bytes), ASC CPU_CONTROL 0x44 (bit 4 run) / STATUS 0x48.
 *  - m1n1 kboot.c get_notchless_fb() (MIT, already in this tree): the notch-free
 *    16:x height of a notched panel.
 */

/* One iop-dcp-nub "segment-ranges" entry (24 bytes, the layout m1n1's adt.h already uses) */
struct display_seg {
    u64 phys;
    u64 iova;
    u64 remap;
    u32 size;
    u32 flags;
};

#define DISPLAY_SEG_FLAGS_TEXT  1u
#define DISPLAY_SEG_FLAGS_OSLOG 0xau
#define DISPLAY_PAGE            0x4000ull

/* DCP firmware images known for T8122 (iop-dcp-nub "uuid") */
struct display_dcp_image {
    const char *uuid;
    const char *os;  /* the OS firmware that loads it */
    bool iboot_epic; /* the macOS 12-14 DCP interface m1n1's dcp_iboot.c speaks */
};

const struct display_dcp_image *display_dcp_image_lookup(const char *uuid, u32 len);

/*
 * Copies segment name number idx of a ';'-separated ADT "segment-names" list into out
 * (NUL-terminated, cut to out_len - 1). Returns false if the list has no such entry.
 */
bool display_seg_name(const char *names, u32 names_len, u32 idx, char *out, u32 out_len);

/*
 * The __OS_LOG segment: flags 0xa and named __OS_LOG. Returns its index, -1 if there is
 * none, -2 if there is more than one or the flags and the name disagree.
 */
int display_find_oslog(const struct display_seg *segs, u32 count, const char *names, u32 names_len);

/* Where a physical range lies in the assisted launch layout (all ends exclusive) */
struct display_ram_layout {
    u64 dram_base, dram_end;   /* /chosen dram-base, + dram-size */
    u64 m1n1_base;             /* boot args phys_base: m1n1 and its heap start here */
    u64 guest_base, guest_end; /* the RAM the guest's memory map hands to Windows */
};

enum display_region {
    DISPLAY_REGION_OUTSIDE_DRAM = 0,
    DISPLAY_REGION_BELOW_M1N1,  /* DRAM below boot args phys_base (iBoot's) */
    DISPLAY_REGION_M1N1,        /* m1n1's image and heap */
    DISPLAY_REGION_GUEST,       /* RAM Windows may allocate */
    DISPLAY_REGION_ABOVE_GUEST, /* DRAM above the guest's RAM */
    DISPLAY_REGION_SPANS,       /* crosses one of the borders above */
    DISPLAY_REGION_BAD,         /* empty, wraps, or an inconsistent layout */
};

enum display_region display_region_classify(const struct display_ram_layout *l, u64 base, u64 size);
const char *display_region_name(enum display_region r);

/*
 * The notch-free height of a notched panel: the largest 16:x (x whole) height that fits,
 * as m1n1's get_notchless_fb() computes it. 2560x1664 (J613) -> 1600, i.e. 64 rows under
 * the notch, the number the Aurora J613 device tree gives. Returns height unchanged when
 * the panel is already 16:x or the input is unusable.
 */
u32 display_notch_safe_height(u32 width, u32 height);

/* Read 8 bytes of physical memory; false on a fault. */
typedef bool (*display_read64_fn)(void *ctx, u64 pa, u64 *val);

enum display_dart_walk {
    DISPLAY_DART_MAPPED = 0,
    DISPLAY_DART_NO_TTBR,
    DISPLAY_DART_NO_L1,
    DISPLAY_DART_NO_L2,
    DISPLAY_DART_FAULT,
};

/*
 * Translate one DVA through a T8110 stream, read only: ttbr is the stream's TTBR register
 * value. On DISPLAY_DART_MAPPED, *pa is the physical address of dva.
 */
enum display_dart_walk display_dart_t8110_translate(u32 ttbr, u64 dva, display_read64_fn rd,
                                                    void *ctx, u64 *pa);

#define DISPLAY_T8110_PROTECT          0x200u
#define DISPLAY_T8110_PROTECT_TTBR_TCR 0x1u
#define DISPLAY_T8110_TCR(sid)         (0x1000u + 4u * (u32)(sid))
#define DISPLAY_T8110_TTBR(sid)        (0x1400u + 4u * (u32)(sid))
#define DISPLAY_T8110_STREAMS          256u
#define DISPLAY_ASC_CPU_CONTROL        0x44u
#define DISPLAY_ASC_CPU_STATUS         0x48u
#define DISPLAY_ASC_CPU_CONTROL_RUN    0x10u

#endif
