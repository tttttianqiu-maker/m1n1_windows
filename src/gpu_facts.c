/* SPDX-License-Identifier: MIT */

#include "gpu_facts.h"

#ifdef GPU_FACTS_HOST_TEST
#include <string.h>
#else
#include "string.h"
#endif

/*
 * Adapted from aurora-silicon/aura 416c096b src/gfx_fw_image_info.h (MIT),
 * gfx_fw_parse_image_fields() / gfx_fw_parse_image_info() / gfx_fw_parse_image_info_27():
 *   +0x00 branch over the header, +0x04 'uuid', +0x08 version 5, +0x0c RTKit string offset,
 *   +0x14 16-byte UUID, +0x2c patchbay offset, +0x30 patchbay size, +0x34 text size.
 */
bool gpu_fw_parse_image_info(const u32 hdr[GPU_FW_HDR_WORDS], u32 segment_size, bool v27,
                             struct gpu_fw_image_info *out)
{
    if (!hdr || !out)
        return false;
    if (v27 ? (hdr[0] & 0xfc000000u) != 0x14000000u : hdr[0] != GPU_FW_HDR_BRANCH)
        return false;
    if (hdr[1] != GPU_FW_HDR_MAGIC || hdr[2] != GPU_FW_HDR_VER || !hdr[13] ||
        hdr[13] > segment_size || hdr[11] > hdr[13] || hdr[12] > hdr[13] - hdr[11])
        return false;

    struct gpu_fw_image_info found = {
        .rtkit_version_offset = hdr[3],
        .patchbay_offset = hdr[11],
        .patchbay_size = hdr[12],
        .text_size = hdr[13],
    };
    memcpy(found.uuid, &hdr[5], sizeof(found.uuid));
    *out = found;
    return true;
}

/* Adapted from aura 416c096b src/gfx_fw_image_info.h (MIT) gfx_fw_parse_rtkit_version() */
bool gpu_fw_parse_rtkit_version(const u8 bytes[GPU_FW_VERSION_MAX], char out[GPU_FW_VERSION_MAX])
{
    if (!bytes || !out || memcmp(bytes, "RTKit-", 6))
        return false;
    for (u32 i = 0; i < GPU_FW_VERSION_MAX; i++) {
        if (!bytes[i]) {
            if (i <= 6)
                return false;
            memcpy(out, bytes, i + 1);
            return true;
        }
        if (bytes[i] < 0x20 || bytes[i] > 0x7e)
            return false;
    }
    return false;
}

/*
 * Facts from aura 416c096b src/firmware.c gfx_fw_images[] (MIT AND GPL-2.0-only; values only):
 * the image iBoot loads into gfx-asc on the M3 Air (J613, chip revision C0, RTKit
 * 2419.140.12). aura marks it experimental: its ABI is assumed to be the 14.8.3 G15S one
 * and has never been validated. 26.x/27.2 G15G images are told apart by the segment layout.
 */
static const struct gpu_fw_image gpu_fw_images[] = {
    {"g15g build c0", "14.8.3",
     {0xdf, 0x69, 0x7f, 0x05, 0xf6, 0xb5, 0x33, 0xef, 0xa1, 0x37, 0x61, 0xc4, 0xa7, 0x3d, 0x66,
      0x6a},
     0x5d54a, 0x1e8, 0x64000},
};

const struct gpu_fw_image *gpu_fw_image_lookup(const struct gpu_fw_image_info *info)
{
    if (!info)
        return NULL;
    for (size_t i = 0; i < sizeof(gpu_fw_images) / sizeof(gpu_fw_images[0]); i++) {
        const struct gpu_fw_image *img = &gpu_fw_images[i];
        if (!memcmp(img->uuid, info->uuid, sizeof(img->uuid)) &&
            img->patchbay_offset == info->patchbay_offset &&
            img->patchbay_size == info->patchbay_size && img->text_size == info->text_size)
            return img;
    }
    return NULL;
}

void gpu_uuid_format(const u8 uuid[16], char out[37])
{
    static const char hex[] = "0123456789ABCDEF";
    u32 o = 0;

    for (u32 i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            out[o++] = '-';
        out[o++] = hex[uuid[i] >> 4];
        out[o++] = hex[uuid[i] & 0xf];
    }
    out[o] = 0;
}

/* names up to its NUL (or names_len), without one trailing ';', equals want */
static bool names_equal(const char *names, u32 names_len, const char *want)
{
    u32 n = 0;
    while (n < names_len && names[n])
        n++;
    if (n && names[n - 1] == ';')
        n--;
    return n == strlen(want) && !memcmp(names, want, n);
}

enum gpu_fw_layout gpu_fw_layout(const char *names, u32 names_len, u32 seg_count)
{
    if (!names || !names_len)
        return GPU_LAYOUT_UNKNOWN;
    if (seg_count == 2 && names_equal(names, names_len, "__TEXT;__DATA"))
        return GPU_LAYOUT_TEXT_DATA;
    if (seg_count == 3 && names_equal(names, names_len, "__TEXT;__DATA;__DATA_SHARED_RO"))
        return GPU_LAYOUT_TEXT_DATA_SHRO;
    return GPU_LAYOUT_UNKNOWN;
}

const char *gpu_fw_layout_name(enum gpu_fw_layout l)
{
    switch (l) {
        case GPU_LAYOUT_TEXT_DATA:
            return "__TEXT;__DATA (14.x/26.x)";
        case GPU_LAYOUT_TEXT_DATA_SHRO:
            return "__TEXT;__DATA;__DATA_SHARED_RO (27.2)";
        default:
            return "unknown";
    }
}

bool gpu_range_readable(u64 base, u64 size, u64 dram_base, u64 dram_end, const u64 *carveouts,
                        size_t n)
{
    if (!size || base + size < base || base < dram_base || base + size > dram_end)
        return false;
    for (size_t i = 0; i < n; i++) {
        u64 cb = carveouts[2 * i], ce = cb + carveouts[2 * i + 1];
        if (base < ce && base + size > cb)
            return false;
    }
    return true;
}
