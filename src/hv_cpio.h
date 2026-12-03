/* SPDX-License-Identifier: MIT */

#ifndef HV_CPIO_H
#define HV_CPIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* First member of a newc ("070701"/"070702") cpio archive whose name ends
 * with suffix (same rule as tools/j613/extract-tpmtfw.py). The Asahi stub
 * ESP's vendorfw/firmware.cpio carries apple/tpmtfw-j613.bin this way.
 * Returns false if absent or if the archive is malformed before it. */
bool hv_cpio_find_suffix(const void *archive, size_t size, const char *suffix,
                         const void **data, size_t *data_size);

/* Like hv_cpio_find_suffix, but name is a whole file name: the member is
 * "name" itself or ends with "/name" (brcm/<name>, vendorfw/brcm/<name>). */
bool hv_cpio_find_file(const void *archive, size_t size, const char *name, const void **data,
                       size_t *data_size);

/* Validates a trackpad firmware "HIDF" container (extract-tpmtfw.py
 * check_hidf()) and returns its used length (header + data), or 0. */
size_t hv_hidf_check(const void *blob, size_t size);

#endif
