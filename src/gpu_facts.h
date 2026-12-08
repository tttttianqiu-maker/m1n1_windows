/* SPDX-License-Identifier: MIT */
#ifndef GPU_FACTS_H
#define GPU_FACTS_H

#ifdef GPU_FACTS_HOST_TEST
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
 * J613 (T8122, AGX G15G) GPU identity: the pure part of `j613 gpu probe` (hv_gpu.c does the
 * ADT reads, the guarded DRAM reads and the logging), host-tested in tests/gpu_facts_test.c.
 * Nothing here touches hardware.
 *
 * Sources:
 *  - aurora-silicon/aura 416c096b src/gfx_fw_image_info.h (MIT): the GFX firmware image-info
 *    header (0x38 bytes at __TEXT + 0x4200, behind a "b +0x44" branch; at __TEXT + 0x200
 *    behind any B on the 27.x images), its field layout and the bounded "RTKit-" version
 *    string check. Adapted below (gpu_fw_parse_image_info, gpu_fw_parse_rtkit_version).
 *  - aura 416c096b src/firmware.c (MIT AND GPL-2.0-only), facts only: the image iBoot loads
 *    on the J613 ("g15g build c0", RTKit 2419.140.12, the 14.8.3 G15G image) and its header
 *    values; the rule that the header identifies an image but never proves its ABI.
 *  - aura 416c096b src/kboot_gpu26.c (MIT AND GPL-2.0-only), facts only: the gfx-asc
 *    segment layouts (__TEXT;__DATA = 14.x/26.x handoff version 1, __TEXT;__DATA;
 *    __DATA_SHARED_RO = 27.2 handoff version 2) and the four /arm-io/sgx UAT regions
 *    (gpu-region = ttbs, gfx-shared-region = pagetables, gfx-handoff = handoff,
 *    gfx-shared-l2-region = pagetables-l2).
 */

#define GPU_FW_HDR_OFFSET    0x4200u
#define GPU_FW_HDR_OFFSET_27 0x200u
#define GPU_FW_HDR_BRANCH    0x14000011u /* b +0x44 */
#define GPU_FW_HDR_MAGIC     0x64697575u /* 'uuid' LE */
#define GPU_FW_HDR_VER       5u
#define GPU_FW_HDR_SIZE      0x38u
#define GPU_FW_HDR_WORDS     (GPU_FW_HDR_SIZE / 4u)
#define GPU_FW_VERSION_MAX   64u

struct gpu_fw_image_info {
    u8 uuid[16];
    u32 rtkit_version_offset;
    u32 patchbay_offset;
    u32 patchbay_size;
    u32 text_size;
};

/*
 * Parses an image-info header read from __TEXT (+0x4200, or +0x200 with v27). segment_size is
 * the ADT __TEXT size; the header's own sizes must fit in it. False on anything else.
 */
bool gpu_fw_parse_image_info(const u32 hdr[GPU_FW_HDR_WORDS], u32 segment_size, bool v27,
                             struct gpu_fw_image_info *out);

/* One NUL-terminated printable "RTKit-..." string from the 64 bytes at the header's offset */
bool gpu_fw_parse_rtkit_version(const u8 bytes[GPU_FW_VERSION_MAX], char out[GPU_FW_VERSION_MAX]);

/* GFX images known for T8122 (by their image-info header) */
struct gpu_fw_image {
    const char *name;
    const char *os; /* the OS firmware that carries it */
    u8 uuid[16];
    u32 patchbay_offset, patchbay_size, text_size;
};

const struct gpu_fw_image *gpu_fw_image_lookup(const struct gpu_fw_image_info *info);

/* 8-4-4-4-12 upper-case hex of a 16-byte UUID; out must hold 37 bytes */
void gpu_uuid_format(const u8 uuid[16], char out[37]);

/* The gfx-asc segment layout, from its ';'-separated "segment-names" list */
enum gpu_fw_layout {
    GPU_LAYOUT_UNKNOWN = 0,
    GPU_LAYOUT_TEXT_DATA,       /* __TEXT;__DATA: 14.x and 26.x (aura "m3-handoff-version 1") */
    GPU_LAYOUT_TEXT_DATA_SHRO,  /* __TEXT;__DATA;__DATA_SHARED_RO: 27.2 ("version 2") */
};

enum gpu_fw_layout gpu_fw_layout(const char *names, u32 names_len, u32 seg_count);
const char *gpu_fw_layout_name(enum gpu_fw_layout l);

/*
 * Whether [base, base + size) may be read as plain DRAM: inside [dram_base, dram_end), no wrap,
 * and outside every carveout (n pairs of base/size). TrustZone carveouts SError when read.
 */
bool gpu_range_readable(u64 base, u64 size, u64 dram_base, u64 dram_end, const u64 *carveouts,
                        size_t n);

/* HV_GPU_F_*: the result of `j613 gpu probe` (also in tools/j613/gpu.py) */
#define HV_GPU_F_DONE          (1u << 0)
#define HV_GPU_F_SGX           (1u << 1)  /* /arm-io/sgx present */
#define HV_GPU_F_ASC           (1u << 2)  /* /arm-io/gfx-asc present */
#define HV_GPU_F_PRELOADED     (1u << 3)  /* iop-gfx-nub pre-loaded = 1 */
#define HV_GPU_F_HEADER        (1u << 4)  /* image-info header parsed */
#define HV_GPU_F_IMAGE_KNOWN   (1u << 5)  /* header matches a known T8122 image */
#define HV_GPU_F_LAYOUT_27     (1u << 6)  /* __TEXT;__DATA;__DATA_SHARED_RO */
#define HV_GPU_F_RTKIT         (1u << 7)  /* RTKit version string read */
#define HV_GPU_F_POWER_ON      (1u << 8)  /* PMGR: sgx powered (PS_ACTUAL active) */
#define HV_GPU_F_POWER_OFF     (1u << 9)  /* PMGR: sgx (or a parent) not powered */
#define HV_GPU_F_FW_IN_GUEST   (1u << 10) /* a gfx-asc segment lies in Windows' RAM */
#define HV_GPU_F_UAT_IN_GUEST  (1u << 11) /* a UAT region lies in Windows' RAM */
#define HV_GPU_F_NOT_READABLE  (1u << 12) /* header outside plain DRAM / in a carveout */
#define HV_GPU_F_READ_FAULT    (1u << 13) /* a guarded read faulted */
#define HV_GPU_F_LAYOUT_14     (1u << 14) /* __TEXT;__DATA */

#endif
