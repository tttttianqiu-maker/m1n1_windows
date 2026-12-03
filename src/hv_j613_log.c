/* SPDX-License-Identifier: MIT */

/*
 * m1n1 glue for the J613 standalone log: where the RAM ring lives, the
 * console tap, and the ESP write. The ring and file format are in
 * hv_j613_logring.c (host-tested); the FAT write is rust/src/esp_log.rs.
 */

#include "hv_j613_log.h"
#include "adt.h"
#include "heapblock.h"
#include "hv_j613_logring.h"
#include "iodev.h"
#include "malloc.h"
#include "mcc.h"
#include "memory.h"
#include "string.h"
#include "utils.h"
#include "xnuboot.h"

int rust_esp_write_log(int esp, const void *data, size_t size);

/* 256 KiB of RAM: the whole file bound, so the tail of a long boot always
 * fills the file. */
#define RING_SIZE ((size_t)HV_J613_LOG_FILE_MAX)
/* How much of a recovered previous boot goes into the file; this boot gets
 * the rest of HV_J613_LOG_FILE_MAX. */
#define PREV_MAX    (96u * 1024u)
#define MAX_BUSY    48
#define ERR_SEALED  -100
#define ERR_NO_RING -101
#define CACHE_LINE  64ull

static struct {
    struct hv_j613_logring ring;
    bool started;
    bool active;     /* the tap copies into the ring */
    bool persistent; /* ring in the reserved RAM below the guest */
    bool lost;       /* the heap grew into the ring: its RAM is not ours any more */
    bool sealed;     /* the guest owns NVMe: no more ESP writes */
    u64 base;
    char *prev;
    size_t prev_len;
    u64 prev_seq;
    u64 prev_dropped;
    char *out;
} lg;

/* dc cvac on whole lines (memory.c's range ops step from the unaligned start
 * and can miss the last line of a short range), then wait for completion. */
static void clean_to_dram(const void *addr, size_t length)
{
    u64 start = (u64)addr & ~(CACHE_LINE - 1);
    u64 end = ALIGN_UP((u64)addr + length, CACHE_LINE);

    dc_cvac_range((void *)start, end - start);
    sysop("dsb sy");
}

static void tap(const void *buf, size_t length)
{
    if (!lg.active)
        return;
    /* heapblock never shrinks; once its top passes the ring base the RAM is
     * the heap's, so stop writing there (the next boot then finds a broken
     * header or garbage, which it sanitizes or ignores). */
    if (lg.persistent && (u64)heapblock_peek() > lg.base) {
        lg.active = false;
        lg.lost = true;
        return;
    }
    hv_j613_logring_write(&lg.ring, buf, length, lg.persistent ? clean_to_dram : NULL);
}

static size_t add_busy(struct hv_j613_log_range *busy, size_t n, u64 base, u64 size)
{
    if (n < MAX_BUSY && size)
        busy[n++] = (struct hv_j613_log_range){base, size};
    return n;
}

/* Every {u64 base, u64 size} property of an ADT node (memory-map style). */
static size_t add_map_node(struct hv_j613_log_range *busy, size_t n, const char *path)
{
    int node = adt_path_offset(adt, path);
    int count, offset;

    if (node < 0)
        return n;
    count = adt_get_property_count(adt, node);
    offset = adt_first_property_offset(adt, node);
    for (int i = 0; i < count; i++) {
        const struct adt_property *prop = adt_get_property_by_offset(adt, offset);
        u64 range[2];

        if (!prop)
            break;
        if (prop->size == sizeof(range)) {
            memcpy(range, prop->value, sizeof(range));
            n = add_busy(busy, n, range[0], range[1]);
        }
        offset += sizeof(*prop) + ALIGN_UP(prop->size, 4);
    }
    return n;
}

static bool place_ring(u64 guest_base, u64 *base)
{
    struct hv_j613_log_range busy[MAX_BUSY];
    size_t n = 0;

    n = add_busy(busy, n, cur_boot_args.video.base,
                 (u64)cur_boot_args.video.stride * cur_boot_args.video.height);
    for (size_t i = 0; i < mcc_carveout_count && mcc_carveouts[i].base; i++)
        n = add_busy(busy, n, mcc_carveouts[i].base, mcc_carveouts[i].size);
    n = add_map_node(busy, n, "/chosen/memory-map");
    n = add_map_node(busy, n, "/chosen/carveout-memory-map");
    return hv_j613_log_place(guest_base, RING_SIZE, cur_boot_args.phys_base, (u64)heapblock_peek(),
                             busy, n, base);
}

void hv_j613_log_start(u64 guest_base)
{
    void *mem;
    u64 base;

    if (lg.started)
        return;
    lg.started = true;
    /* Allocate first: place_ring() then sees the final heap top. */
    lg.out = malloc(HV_J613_LOG_FILE_MAX);
    lg.prev = malloc(PREV_MAX);

    if (place_ring(guest_base, &base)) {
        mem = (void *)base;
        if (lg.prev)
            lg.prev_len = hv_j613_logring_recover(mem, RING_SIZE, lg.prev, PREV_MAX, &lg.prev_seq,
                                                  &lg.prev_dropped);
        lg.persistent = true;
        lg.base = base;
        hv_j613_logring_format(&lg.ring, mem, RING_SIZE, lg.prev_seq + 1, clean_to_dram);
    } else {
        mem = malloc(RING_SIZE);
        if (!mem || !hv_j613_logring_format(&lg.ring, mem, RING_SIZE, 1, NULL)) {
            printf("j613 log: no RAM for the log ring, no log this boot\n");
            return;
        }
    }
    lg.active = true;
    iodev_console_set_tap(tap);
    if (lg.persistent)
        printf("j613 log: ring at 0x%lx (%lu KiB) below the guest, boot %lu, previous boot: %s"
               " (%lu bytes)\n",
               lg.base, (u64)RING_SIZE / 1024, lg.ring.hdr->boot_seq,
               lg.prev_len ? "recovered" : "none", (u64)lg.prev_len);
    else
        printf("j613 log: ring on the heap (no free RAM below the guest), this boot only\n");
}

u64 hv_j613_log_heap_limit(u64 guest_base)
{
    return lg.active && lg.persistent ? lg.base : guest_base;
}

int hv_j613_log_save(int esp, const char *reason)
{
    char banner[320];
    size_t n;
    int ret;

    if (lg.sealed) {
        printf("j613 log: not written (%s): the guest owns NVMe\n", reason);
        return ERR_SEALED;
    }
    if (!lg.ring.hdr || !lg.out)
        return ERR_NO_RING;

    printf("j613 log: writing m1n1/j613-standalone.log on ESP %d (%s)\n", esp, reason);
    snprintf(banner, sizeof(banner),
             "m1n1 J613 standalone log, written %s\n"
             "ring: %s at 0x%lx, boot %lu; previous boot: %s\n",
             reason,
             lg.lost         ? "LOST (the heap grew into it)"
             : lg.persistent ? "RAM below the guest"
                             : "heap, this boot only",
             lg.persistent ? lg.base : (u64)lg.ring.hdr, lg.persistent ? lg.ring.hdr->boot_seq : 1,
             lg.prev_len ? "recovered from RAM (DRAM survived the reset)"
                         : "none (no valid ring in RAM)");

    struct hv_j613_log_parts parts = {
        .banner = banner,
        .prev = lg.prev,
        .prev_len = lg.prev_len,
        .prev_seq = lg.prev_seq,
        .prev_dropped = lg.prev_dropped,
        .prev_max = PREV_MAX,
        .cur = lg.lost ? NULL : &lg.ring,
        .cur_seq = lg.prev_seq + 1,
    };
    n = hv_j613_log_compose(lg.out, HV_J613_LOG_FILE_MAX, &parts);
    ret = rust_esp_write_log(esp, lg.out, n);
    if (ret)
        printf("j613 log: ESP write failed (%d), the file is unchanged or partial\n", ret);
    else
        printf("j613 log: %lu bytes written\n", (u64)n);
    return ret;
}

void hv_j613_log_seal(void)
{
    lg.sealed = true;
}

void hv_j613_log_stop(void)
{
    if (!lg.started)
        return;
    iodev_console_set_tap(NULL);
    /* The proxy may hand this RAM out: drop the header so a later boot does
     * not take whatever lands there for a log. */
    if (lg.active && lg.persistent) {
        lg.ring.hdr->magic = 0;
        clean_to_dram(lg.ring.hdr, sizeof(*lg.ring.hdr));
    }
    lg.active = false;
}
