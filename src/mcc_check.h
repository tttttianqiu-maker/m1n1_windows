/* SPDX-License-Identifier: MIT */

#ifndef MCC_CHECK_H
#define MCC_CHECK_H

/*
 * Pure checks behind the MCC carveout unmap, the T8122 memory diagnostics and the
 * opt-in T8122 CPU tuning switch (no MMIO, no ADT walk), so the host tests can run
 * them. Facts from aurora-silicon/aura src/mcc.c 416c096b (MIT AND GPL-2.0-only:
 * facts only, reimplemented here) and upstream m1n1 src/mcc.c.
 */

#ifdef MCC_CHECK_HOST_TEST
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
#ifndef BIT
#define BIT(x) (1UL << (x))
#endif
#else
#include "types.h"
#include "utils.h"
#endif

struct mcc_range {
    u64 base;
    u64 size;
};

/*
 * An ADT count stored in 4 or 8 bytes (the width differs between boards; aura 95e31266).
 * 0 with the value in min..INT32_MAX, -1 when missing, of another width or out of range.
 */
int mcc_check_count(const void *value, u32 len, u32 min, u32 *out);

/*
 * One {u64 base, u64 size} entry of /chosen/carveout-memory-map: 0 when it is 16 bytes,
 * non-empty, page aligned and inside DRAM [dram_base, dram_base + dram_size), -1 otherwise.
 */
int mcc_check_adt_range(const void *value, u32 len, u64 dram_base, u64 dram_size, u64 page,
                        struct mcc_range *out);

/*
 * A TZ window as the MCC plane registers give it (start and end in 4 KiB pages, end
 * inclusive, ORed with the DRAM base: upstream m1n1 decode, so a register that already
 * holds the base bits decodes the same). 0 with the range, -1 for empty or
 * inverted bounds (iBoot leaves those on disabled slots), -2 for a window outside DRAM.
 */
int mcc_check_tz_window(u32 start_reg, u32 end_reg, u64 dram_base, u64 dram_size,
                        struct mcc_range *out);

/* Whether every range in need[] lies inside one window of win[] (true when need is empty). */
bool mcc_check_windows_cover(const struct mcc_range *win, size_t nwin, const struct mcc_range *need,
                             size_t nneed);

/* Whether [a, a + asz) and [b, b + bsz) share a byte (empty ranges never do). */
bool mcc_check_overlap(u64 a, u64 asz, u64 b, u64 bsz);

/* Index of the first range that overlaps [base, base + size), or -1. */
int mcc_check_first_overlap(const struct mcc_range *r, size_t n, u64 base, u64 size);

/*
 * Opt-in T8122 CPU setup, one piece at a time (`j613 m3 <name>`, proxy P_HV_M3_TUNE).
 * Since EXP-20261107-024 the fork runs T8122 with features_t8122 only (fast_ipi + cyc_ovrd):
 * the bundle of upstream features_m3 + T8122 chicken bits reset the Air ~1 s into the guest
 * and was never bisected. Each bit is one piece of that bundle (aura features_m3 and
 * init_t8122_everest/sawtooth, src/chickens.c 416c096b), so one hardware run tests one piece.
 */
#define M3_TUNE_P_CHICKENS BIT(0) /* init_t8122_everest() on the P cores */
#define M3_TUNE_E_CHICKENS BIT(1) /* init_t8122_sawtooth() on the E cores */
#define M3_TUNE_DC_MVA     BIT(2) /* HID4/EHID4 DISABLE_DC_MVA | DISABLE_DC_SW_L2_OPS */
#define M3_TUNE_SIQ        BIT(3) /* SIQ_CFG_EL1 = 2 (features_m3 siq_cfg route 2) */
#define M3_TUNE_CNTRDIR    BIT(4) /* AGTCNTRDIR_EL1/EL12 = 0, copied to guest CPUs by hv */
#define M3_TUNE_WFI_RET    BIT(5) /* CYC_OVRD: clear DISABLE_WFI_RET (aura init_cpu) */
#define M3_TUNE_NEX_PG     BIT(6) /* HID13 reset cycles 12 + HID14 NEX power gating */
#define M3_TUNE_ACC_BP     BIT(7) /* ACC_CFG BP_SLEEP(3): branch predictor kept over sleep */
#define M3_TUNE_COUNT      8
#define M3_TUNE_ALL        ((u32)BIT(M3_TUNE_COUNT) - 1)

/* Short name of tuning bit @index ("p-chickens", ...), or NULL past the last one. */
const char *mcc_check_m3_tune_name(u32 index);

#endif
