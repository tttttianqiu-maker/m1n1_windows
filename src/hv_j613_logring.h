/* SPDX-License-Identifier: MIT */

#ifndef HV_J613_LOGRING_H
#define HV_J613_LOGRING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * J613 standalone log: a RAM ring of m1n1's console output (pure logic,
 * host-tested in tests/hv_j613_logring_test.c; the m1n1 glue is
 * hv_j613_log.c).
 *
 * The ring is self-describing so that a later boot can tell whether DRAM
 * survived the reset: a header with a magic, the region size, a boot
 * sequence number and a check value over those fields, then the data. Only
 * `head` (bytes ever written) changes after formatting; it is one aligned
 * 64-bit store, so a reset can never leave it torn. A header that does not
 * check out is treated as "no previous log".
 */

#define HV_J613_LOGRING_MAGIC   0x31474f4c3331364aULL /* "J613LOG1" in memory */
#define HV_J613_LOGRING_VERSION 1u

/* Bound of m1n1/j613-standalone.log on the ESP (rust/src/esp_log.rs). */
#define HV_J613_LOG_FILE_MAX (256u * 1024u)

struct hv_j613_logring_header {
    uint64_t magic;
    uint32_t version;
    uint32_t header_size;
    uint64_t data_size;
    uint64_t boot_seq;
    uint64_t check; /* over magic, version, header_size, data_size, boot_seq */
    uint64_t head;  /* bytes ever written; the next byte goes to head % data_size */
    uint64_t reserved[2];
};

struct hv_j613_logring {
    struct hv_j613_logring_header *hdr;
    char *data;
    uint64_t size;
};

struct hv_j613_log_range {
    uint64_t base;
    uint64_t size;
};

/* Called with each byte range the ring changed (data, then the header), so
 * the m1n1 glue can clean it to DRAM. May be NULL. */
typedef void (*hv_j613_logring_clean_fn)(const void *addr, size_t length);

/* True when mem[0..mem_size) holds a ring header that checks out for a
 * region of exactly this size. */
bool hv_j613_logring_valid(const void *mem, size_t mem_size);

/* Formats a fresh, empty ring over mem. False if mem_size cannot hold the
 * header and at least one data byte. */
bool hv_j613_logring_format(struct hv_j613_logring *ring, void *mem, size_t mem_size,
                            uint64_t boot_seq, hv_j613_logring_clean_fn clean);

void hv_j613_logring_write(struct hv_j613_logring *ring, const void *buf, size_t length,
                           hv_j613_logring_clean_fn clean);

/* Copies the newest min(max, stored) bytes, oldest first, to out and
 * returns the count; *dropped (may be NULL) gets the number of older bytes
 * that were written but are no longer in out. */
size_t hv_j613_logring_tail(const struct hv_j613_logring *ring, char *out, size_t max,
                            uint64_t *dropped);

/* For a previous boot's region: if it is valid, copies its newest bytes like
 * _tail(), sanitized, and returns the count with *boot_seq set; otherwise
 * returns 0 with *boot_seq = 0 and *dropped = 0. Never trusts head beyond
 * the region. */
size_t hv_j613_logring_recover(const void *mem, size_t mem_size, char *out, size_t max,
                               uint64_t *boot_seq, uint64_t *dropped);

/* Replaces bytes other than printable ASCII, '\n', '\r' and '\t' with '?'. */
void hv_j613_log_sanitize(char *text, size_t length);

/* Picks the ring's base: the highest 16 KiB-aligned base with
 * base + size <= below, base >= floor and base >= heap_top, overlapping no
 * busy range. False when there is none. */
bool hv_j613_log_place(uint64_t below, uint64_t size, uint64_t floor, uint64_t heap_top,
                       const struct hv_j613_log_range *busy, size_t busy_count, uint64_t *base);

struct hv_j613_log_parts {
    const char *banner; /* NUL-terminated, first in the file */
    const char *prev;   /* previous boot's recovered text, may be NULL */
    size_t prev_len;
    uint64_t prev_seq;
    uint64_t prev_dropped;
    size_t prev_max;                   /* at most this much of prev goes into the file */
    const struct hv_j613_logring *cur; /* this boot, may be NULL */
    uint64_t cur_seq;
};

/* Builds the file text in out (never more than max bytes, never
 * NUL-terminated): banner, the newest prev_max bytes of the previous boot,
 * then the newest bytes of this boot that still fit. Returns the length. */
size_t hv_j613_log_compose(char *out, size_t max, const struct hv_j613_log_parts *parts);

#endif
