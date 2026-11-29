#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/hv_autonomous_manifest.h"

static struct hv_autonomous_manifest valid_manifest(void)
{
    struct hv_autonomous_manifest manifest = {0};
    memcpy(manifest.magic, HV_AUTONOMOUS_MAGIC, sizeof(manifest.magic));
    manifest.format_version = HV_AUTONOMOUS_FORMAT_VERSION;
    manifest.header_size = HV_AUTONOMOUS_MANIFEST_SIZE;
    manifest.flags = HV_AUTONOMOUS_DISPLAY_PHYSICAL;
    manifest.layout_version = 1;
    manifest.payload_offset = HV_AUTONOMOUS_IMAGE_ALIGNMENT;
    manifest.compressed_size = 0x8000;
    manifest.uncompressed_size = 0x1e00000;
    manifest.crc32 = 0x12345678;
    return manifest;
}

static void expect_error(struct hv_autonomous_manifest *manifest, size_t available,
                         enum hv_autonomous_error expected)
{
    struct hv_autonomous_payload payload = {0};
    enum hv_autonomous_error error = HV_AUTONOMOUS_ERROR_NONE;

    assert(!hv_autonomous_manifest_parse(manifest, available, &payload, &error));
    assert(error == expected);
}

int main(void)
{
    struct hv_autonomous_manifest manifest = valid_manifest();
    struct hv_autonomous_payload payload = {0};
    enum hv_autonomous_error error = HV_AUTONOMOUS_ERROR_MAGIC;
    const size_t available = manifest.payload_offset + manifest.compressed_size;

    assert(hv_autonomous_manifest_parse(&manifest, available, &payload, &error));
    assert(error == HV_AUTONOMOUS_ERROR_NONE);
    assert(payload.compressed == (const uint8_t *)&manifest + manifest.payload_offset);
    assert(payload.compressed_size == manifest.compressed_size);
    assert(payload.uncompressed_size == manifest.uncompressed_size);
    assert(payload.crc32 == manifest.crc32);
    assert(payload.layout_version == manifest.layout_version);
    assert(payload.flags == manifest.flags);

    manifest = valid_manifest();
    manifest.flags = HV_AUTONOMOUS_DISPLAY_PHYSICAL | HV_AUTONOMOUS_DEBUG_MONITOR;
    assert(hv_autonomous_manifest_parse(&manifest, available, &payload, &error));
    assert(payload.flags ==
           (HV_AUTONOMOUS_DISPLAY_PHYSICAL | HV_AUTONOMOUS_DEBUG_MONITOR));

    manifest = valid_manifest();
    manifest.magic[0] ^= 1;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_MAGIC);

    manifest = valid_manifest();
    manifest.header_size--;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_HEADER_SIZE);

    manifest = valid_manifest();
    manifest.format_version++;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_VERSION);

    manifest = valid_manifest();
    manifest.flags = HV_AUTONOMOUS_DEBUG_MASK;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_FLAGS);

    const uint32_t conflicting_debug_flags[] = {0x14, 0x18, 0x1c};
    for (size_t i = 0; i < sizeof(conflicting_debug_flags) /
                                      sizeof(conflicting_debug_flags[0]);
         i++) {
        manifest = valid_manifest();
        manifest.flags = conflicting_debug_flags[i];
        expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_FLAGS);
    }

    manifest = valid_manifest();
    manifest.layout_version++;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_LAYOUT_VERSION);

    /* J613 layout id: accepted by the parser; the runtime binds it to T8122. */
    {
        struct hv_autonomous_payload j613_payload;
        enum hv_autonomous_error j613_error;

        manifest = valid_manifest();
        manifest.layout_version = HV_AUTONOMOUS_LAYOUT_J613;
        assert(hv_autonomous_manifest_parse(&manifest, available, &j613_payload, &j613_error));
        assert(j613_payload.layout_version == HV_AUTONOMOUS_LAYOUT_J613);
        manifest.layout_version = HV_AUTONOMOUS_LAYOUT_J613 + 1;
        expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_LAYOUT_VERSION);
        manifest.layout_version = 0;
        expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_LAYOUT_VERSION);
    }

    manifest = valid_manifest();
    manifest.payload_offset++;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_PAYLOAD_ALIGNMENT);

    manifest = valid_manifest();
    manifest.compressed_size = 0;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_PAYLOAD_SIZE);

    manifest = valid_manifest();
    manifest.uncompressed_size = 0;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_PAYLOAD_SIZE);

    manifest = valid_manifest();
    expect_error(&manifest, sizeof(manifest) - 1, HV_AUTONOMOUS_ERROR_TRUNCATED);

    manifest = valid_manifest();
    expect_error(&manifest, available - 1, HV_AUTONOMOUS_ERROR_PAYLOAD_BOUNDS);

    manifest = valid_manifest();
    manifest.payload_offset = UINT64_MAX - HV_AUTONOMOUS_IMAGE_ALIGNMENT + 1;
    manifest.compressed_size = HV_AUTONOMOUS_IMAGE_ALIGNMENT;
    expect_error(&manifest, available, HV_AUTONOMOUS_ERROR_INTEGER_OVERFLOW);

    assert(!hv_autonomous_manifest_parse(NULL, available, &payload, &error));
    assert(error == HV_AUTONOMOUS_ERROR_NULL);
    assert(!hv_autonomous_manifest_parse(&manifest, available, NULL, &error));
    assert(error == HV_AUTONOMOUS_ERROR_NULL);
    assert(!hv_autonomous_manifest_parse(&manifest, available, &payload, NULL));

    puts("hv_autonomous_manifest_test: ok");
    return 0;
}
