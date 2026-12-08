/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/gpu_facts.h"

/* The J613's 14.8.3 G15G header values (aura 416c096b src/firmware.c, facts) */
static const u8 c0_uuid[16] = {0xdf, 0x69, 0x7f, 0x05, 0xf6, 0xb5, 0x33, 0xef,
                               0xa1, 0x37, 0x61, 0xc4, 0xa7, 0x3d, 0x66, 0x6a};

static void make_header(u32 hdr[GPU_FW_HDR_WORDS], u32 branch)
{
    memset(hdr, 0, GPU_FW_HDR_SIZE);
    hdr[0] = branch;
    hdr[1] = GPU_FW_HDR_MAGIC;
    hdr[2] = GPU_FW_HDR_VER;
    hdr[3] = 0x5e000; /* RTKit string offset */
    hdr[4] = 0x5e100;
    memcpy(&hdr[5], c0_uuid, sizeof(c0_uuid));
    hdr[11] = 0x5d54a;
    hdr[12] = 0x1e8;
    hdr[13] = 0x64000;
}

static void test_header(void)
{
    u32 hdr[GPU_FW_HDR_WORDS];
    struct gpu_fw_image_info info;

    make_header(hdr, GPU_FW_HDR_BRANCH);
    assert(gpu_fw_parse_image_info(hdr, 0x64000, false, &info));
    assert(!memcmp(info.uuid, c0_uuid, 16));
    assert(info.rtkit_version_offset == 0x5e000 && info.text_size == 0x64000);
    const struct gpu_fw_image *img = gpu_fw_image_lookup(&info);
    assert(img && !strcmp(img->name, "g15g build c0") && !strcmp(img->os, "14.8.3"));

    /* the ADT segment is smaller than the header's text size */
    assert(!gpu_fw_parse_image_info(hdr, 0x63fff, false, &info));
    /* the 14.x header needs exactly "b +0x44"; the 27.x one any B */
    make_header(hdr, 0x14000012);
    assert(!gpu_fw_parse_image_info(hdr, 0x64000, false, &info));
    assert(gpu_fw_parse_image_info(hdr, 0x64000, true, &info));
    make_header(hdr, 0x94000011); /* BL, not B */
    assert(!gpu_fw_parse_image_info(hdr, 0x64000, true, &info));
    /* magic, version, patchbay bounds */
    make_header(hdr, GPU_FW_HDR_BRANCH);
    hdr[1] ^= 1;
    assert(!gpu_fw_parse_image_info(hdr, 0x64000, false, &info));
    make_header(hdr, GPU_FW_HDR_BRANCH);
    hdr[2] = 4;
    assert(!gpu_fw_parse_image_info(hdr, 0x64000, false, &info));
    make_header(hdr, GPU_FW_HDR_BRANCH);
    hdr[11] = 0x63f00;
    hdr[12] = 0x200; /* patchbay past the text end */
    assert(!gpu_fw_parse_image_info(hdr, 0x64000, false, &info));
    make_header(hdr, GPU_FW_HDR_BRANCH);
    hdr[13] = 0;
    assert(!gpu_fw_parse_image_info(hdr, 0x64000, false, &info));
    assert(!gpu_fw_parse_image_info(NULL, 0x64000, false, &info));

    /* a different UUID or patchbay is not the known image */
    make_header(hdr, GPU_FW_HDR_BRANCH);
    hdr[5] ^= 1;
    assert(gpu_fw_parse_image_info(hdr, 0x64000, false, &info) && !gpu_fw_image_lookup(&info));
    make_header(hdr, GPU_FW_HDR_BRANCH);
    hdr[12] = 0x1f0;
    assert(gpu_fw_parse_image_info(hdr, 0x64000, false, &info) && !gpu_fw_image_lookup(&info));
    assert(!gpu_fw_image_lookup(NULL));
}

static void test_uuid(void)
{
    char out[37];
    gpu_uuid_format(c0_uuid, out);
    assert(!strcmp(out, "DF697F05-F6B5-33EF-A137-61C4A73D666A"));
}

static void test_rtkit(void)
{
    u8 b[GPU_FW_VERSION_MAX];
    char out[GPU_FW_VERSION_MAX];

    memset(b, 0, sizeof(b));
    strcpy((char *)b, "RTKit-2419.140.12");
    assert(gpu_fw_parse_rtkit_version(b, out) && !strcmp(out, "RTKit-2419.140.12"));
    strcpy((char *)b, "RTKit-");
    assert(!gpu_fw_parse_rtkit_version(b, out));
    strcpy((char *)b, "rtkit-1");
    assert(!gpu_fw_parse_rtkit_version(b, out));
    strcpy((char *)b, "RTKit-1\x01");
    assert(!gpu_fw_parse_rtkit_version(b, out));
    memset(b, 'A', sizeof(b)); /* no NUL in 64 bytes */
    memcpy(b, "RTKit-", 6);
    assert(!gpu_fw_parse_rtkit_version(b, out));
    b[63] = 0; /* NUL at the last byte is fine */
    assert(gpu_fw_parse_rtkit_version(b, out) && strlen(out) == 63);
}

static void test_layout(void)
{
    static const char l14[] = "__TEXT;__DATA";
    static const char l14s[] = "__TEXT;__DATA;";
    static const char l27[] = "__TEXT;__DATA;__DATA_SHARED_RO";

    assert(gpu_fw_layout(l14, sizeof(l14), 2) == GPU_LAYOUT_TEXT_DATA);
    assert(gpu_fw_layout(l14s, sizeof(l14s), 2) == GPU_LAYOUT_TEXT_DATA);
    assert(gpu_fw_layout(l14, sizeof(l14) - 1, 2) == GPU_LAYOUT_TEXT_DATA); /* no NUL */
    assert(gpu_fw_layout(l27, sizeof(l27), 3) == GPU_LAYOUT_TEXT_DATA_SHRO);
    assert(gpu_fw_layout(l14, sizeof(l14), 3) == GPU_LAYOUT_UNKNOWN);
    assert(gpu_fw_layout(l27, sizeof(l27), 2) == GPU_LAYOUT_UNKNOWN);
    assert(gpu_fw_layout("__TEXT;__DATA;__OS_LOG", 23, 3) == GPU_LAYOUT_UNKNOWN);
    assert(gpu_fw_layout("__TEXT", 7, 2) == GPU_LAYOUT_UNKNOWN);
    assert(gpu_fw_layout(l14, 6, 2) == GPU_LAYOUT_UNKNOWN); /* cut short */
    assert(gpu_fw_layout(NULL, 10, 2) == GPU_LAYOUT_UNKNOWN);
    assert(strstr(gpu_fw_layout_name(GPU_LAYOUT_TEXT_DATA_SHRO), "27.2"));
}

static void test_readable(void)
{
    const u64 dram = 0x10000000000ull, end = dram + (16ull << 30);
    const u64 carve[] = {end - 0x4000000, 0x2000000, dram + 0x100000000ull, 0x100000};

    assert(gpu_range_readable(dram + 0x1000, 0x38, dram, end, carve, 2));
    assert(!gpu_range_readable(dram - 0x38, 0x38, dram, end, carve, 2));
    assert(!gpu_range_readable(end - 0x10, 0x38, dram, end, carve, 2));
    assert(!gpu_range_readable(~0ull - 8, 0x38, 0, ~0ull, carve, 0)); /* wraps */
    assert(!gpu_range_readable(dram + 0x1000, 0, dram, end, carve, 2));
    /* inside, overlapping the start of, and just next to a carveout */
    assert(!gpu_range_readable(carve[0] + 0x100, 0x38, dram, end, carve, 2));
    assert(!gpu_range_readable(carve[2] - 0x10, 0x38, dram, end, carve, 2));
    assert(gpu_range_readable(carve[2] - 0x38, 0x38, dram, end, carve, 2));
    assert(gpu_range_readable(carve[2] + carve[3], 0x38, dram, end, carve, 2));
}

int main(void)
{
    test_header();
    test_uuid();
    test_rtkit();
    test_layout();
    test_readable();
    printf("gpu_facts_test: ok\n");
    return 0;
}
