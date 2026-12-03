/* SPDX-License-Identifier: MIT */

#include "hv_cpio.h"

#include <string.h>

#define CPIO_HEADER 110u

static bool hex8(const uint8_t *s, uint32_t *out)
{
    uint32_t value = 0;

    for (int i = 0; i < 8; i++) {
        uint8_t c = s[i];
        value <<= 4;
        if (c >= '0' && c <= '9')
            value |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            value |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            value |= (uint32_t)(c - 'A' + 10);
        else
            return false;
    }
    *out = value;
    return true;
}

static size_t align4(size_t value)
{
    return (value + 3) & ~(size_t)3;
}

/* whole: the name must be exactly suffix or end with "/" + suffix. */
static bool cpio_find(const void *archive, size_t size, const char *suffix, bool whole,
                      const void **data, size_t *data_size)
{
    const uint8_t *base = archive;
    size_t suffix_len, off = 0;

    if (!archive || !suffix || !data || !data_size)
        return false;
    suffix_len = strlen(suffix);

    while (off <= size && size - off >= CPIO_HEADER) {
        const uint8_t *hdr = base + off;
        uint32_t filesize, namesize;
        size_t name_start, body, end;

        if (memcmp(hdr, "070701", 6) != 0 && memcmp(hdr, "070702", 6) != 0)
            return false;
        if (!hex8(hdr + 6 + 8 * 6, &filesize) || !hex8(hdr + 6 + 8 * 11, &namesize) ||
            namesize == 0)
            return false;
        name_start = off + CPIO_HEADER;
        if (size - name_start < namesize)
            return false;
        body = align4(name_start + namesize);
        if (body > size || size - body < filesize)
            return false;
        end = body + filesize;

        /* namesize counts the terminating NUL. */
        const char *name = (const char *)base + name_start;
        size_t name_len = namesize - 1;
        if (name_len == 10 && memcmp(name, "TRAILER!!!", 10) == 0)
            return false;
        if (name_len >= suffix_len &&
            memcmp(name + name_len - suffix_len, suffix, suffix_len) == 0 &&
            (!whole || name_len == suffix_len || name[name_len - suffix_len - 1] == '/')) {
            *data = base + body;
            *data_size = filesize;
            return true;
        }
        off = align4(end);
    }
    return false;
}

bool hv_cpio_find_suffix(const void *archive, size_t size, const char *suffix,
                         const void **data, size_t *data_size)
{
    return cpio_find(archive, size, suffix, false, data, data_size);
}

bool hv_cpio_find_file(const void *archive, size_t size, const char *name, const void **data,
                       size_t *data_size)
{
    return cpio_find(archive, size, name, true, data, data_size);
}

size_t hv_hidf_check(const void *blob, size_t size)
{
    const uint8_t *p = blob;
    uint32_t version, hdr_len, data_len, iface_off;

    if (!blob || size < 32 || memcmp(p, "HIDF", 4) != 0)
        return 0;
    memcpy(&version, p + 4, 4);
    memcpy(&hdr_len, p + 8, 4);
    memcpy(&data_len, p + 12, 4);
    memcpy(&iface_off, p + 16, 4);
    if (version != 1 || hdr_len < 32 || (uint64_t)hdr_len + data_len > size ||
        iface_off >= data_len)
        return 0;
    return (size_t)hdr_len + data_len;
}
