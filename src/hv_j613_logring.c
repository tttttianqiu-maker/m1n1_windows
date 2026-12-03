/* SPDX-License-Identifier: MIT */

#include <string.h>

#include "hv_j613_logring.h"

#define PLACE_ALIGN 0x4000ull

_Static_assert(sizeof(struct hv_j613_logring_header) == 64, "ring header is one cache line");

static uint64_t mix(uint64_t x)
{
    /* splitmix64 finalizer: any single changed field changes the check. */
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

static uint64_t header_check(const struct hv_j613_logring_header *h)
{
    uint64_t c = mix(h->magic);

    c = mix(c ^ ((uint64_t)h->version | ((uint64_t)h->header_size << 32)));
    c = mix(c ^ h->data_size);
    c = mix(c ^ h->boot_seq);
    return c;
}

bool hv_j613_logring_valid(const void *mem, size_t mem_size)
{
    const struct hv_j613_logring_header *h = mem;

    if (!mem || mem_size <= sizeof(*h))
        return false;
    return h->magic == HV_J613_LOGRING_MAGIC && h->version == HV_J613_LOGRING_VERSION &&
           h->header_size == sizeof(*h) && h->data_size == mem_size - sizeof(*h) &&
           h->check == header_check(h);
}

bool hv_j613_logring_format(struct hv_j613_logring *ring, void *mem, size_t mem_size,
                            uint64_t boot_seq, hv_j613_logring_clean_fn clean)
{
    struct hv_j613_logring_header *h = mem;

    if (!ring || !mem || mem_size <= sizeof(*h))
        return false;
    memset(h, 0, sizeof(*h));
    h->magic = HV_J613_LOGRING_MAGIC;
    h->version = HV_J613_LOGRING_VERSION;
    h->header_size = sizeof(*h);
    h->data_size = mem_size - sizeof(*h);
    h->boot_seq = boot_seq;
    h->head = 0;
    h->check = header_check(h);
    ring->hdr = h;
    ring->data = (char *)mem + sizeof(*h);
    ring->size = h->data_size;
    if (clean)
        clean(h, sizeof(*h));
    return true;
}

void hv_j613_logring_write(struct hv_j613_logring *ring, const void *buf, size_t length,
                           hv_j613_logring_clean_fn clean)
{
    const char *p = buf;
    uint64_t head;

    if (!ring || !ring->hdr || !ring->size || !buf || !length)
        return;
    head = ring->hdr->head;
    /* Only the newest ring->size bytes of a huge write can survive. */
    if (length > ring->size) {
        p += length - ring->size;
        head += length - ring->size;
        length = (size_t)ring->size;
    }
    while (length) {
        uint64_t pos = head % ring->size;
        size_t block = length;

        if (block > ring->size - pos)
            block = (size_t)(ring->size - pos);
        memcpy(ring->data + pos, p, block);
        if (clean)
            clean(ring->data + pos, block);
        p += block;
        head += block;
        length -= block;
    }
    /* Data before head: a reset in between loses only this write. */
    ring->hdr->head = head;
    if (clean)
        clean(&ring->hdr->head, sizeof(ring->hdr->head));
}

static size_t copy_tail(const char *data, uint64_t size, uint64_t head, char *out, size_t max,
                        uint64_t *dropped)
{
    uint64_t stored = head < size ? head : size;
    uint64_t take = stored < max ? stored : max;
    uint64_t start = head - take;
    size_t copied = 0;

    if (dropped)
        *dropped = head - take;
    while (copied < take) {
        uint64_t pos = (start + copied) % size;
        size_t block = (size_t)(take - copied);

        if (block > size - pos)
            block = (size_t)(size - pos);
        memcpy(out + copied, data + pos, block);
        copied += block;
    }
    return copied;
}

size_t hv_j613_logring_tail(const struct hv_j613_logring *ring, char *out, size_t max,
                            uint64_t *dropped)
{
    if (dropped)
        *dropped = 0;
    if (!ring || !ring->hdr || !ring->size || !out || !max)
        return 0;
    return copy_tail(ring->data, ring->size, ring->hdr->head, out, max, dropped);
}

size_t hv_j613_logring_recover(const void *mem, size_t mem_size, char *out, size_t max,
                               uint64_t *boot_seq, uint64_t *dropped)
{
    const struct hv_j613_logring_header *h = mem;
    size_t n;

    *boot_seq = 0;
    *dropped = 0;
    if (!out || !max || !hv_j613_logring_valid(mem, mem_size))
        return 0;
    n = copy_tail((const char *)mem + sizeof(*h), h->data_size, h->head, out, max, dropped);
    hv_j613_log_sanitize(out, n);
    *boot_seq = h->boot_seq;
    return n;
}

void hv_j613_log_sanitize(char *text, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)text[i];

        if (c != '\n' && c != '\r' && c != '\t' && (c < 0x20 || c > 0x7e))
            text[i] = '?';
    }
}

static bool overlaps(uint64_t base, uint64_t size, const struct hv_j613_log_range *r)
{
    return r->size && base < r->base + r->size && r->base < base + size;
}

bool hv_j613_log_place(uint64_t below, uint64_t size, uint64_t floor, uint64_t heap_top,
                       const struct hv_j613_log_range *busy, size_t busy_count, uint64_t *base)
{
    uint64_t lowest = floor > heap_top ? floor : heap_top;
    uint64_t candidate;

    if (!size || below < size || !base)
        return false;
    candidate = (below - size) & ~(PLACE_ALIGN - 1);
    /* Each pass either accepts or moves below one busy range; a range is
     * passed at most once because the candidate only moves down. */
    for (size_t pass = 0; pass <= busy_count; pass++) {
        size_t hit = busy_count;

        if (candidate < lowest)
            return false;
        for (size_t i = 0; i < busy_count; i++) {
            if (overlaps(candidate, size, &busy[i])) {
                hit = i;
                break;
            }
        }
        if (hit == busy_count) {
            *base = candidate;
            return true;
        }
        if (busy[hit].base < size)
            return false;
        candidate = (busy[hit].base - size) & ~(PLACE_ALIGN - 1);
    }
    return false;
}

/* ---- file composition ---- */

struct out_buf {
    char *p;
    size_t len;
    size_t max;
};

static void put(struct out_buf *o, const char *s, size_t n)
{
    if (n > o->max - o->len)
        n = o->max - o->len;
    memcpy(o->p + o->len, s, n);
    o->len += n;
}

static void put_str(struct out_buf *o, const char *s)
{
    put(o, s, strlen(s));
}

static void put_u64(struct out_buf *o, uint64_t v)
{
    char digits[20];
    size_t n = 0;

    do {
        digits[sizeof(digits) - 1 - n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    put(o, digits + sizeof(digits) - n, n);
}

size_t hv_j613_log_compose(char *out, size_t max, const struct hv_j613_log_parts *parts)
{
    struct out_buf o = {out, 0, max};
    /* Room kept for the "this boot" header line after the previous boot. */
    const size_t cur_header_room = 96;

    if (!out || !max || !parts)
        return 0;
    if (parts->banner)
        put_str(&o, parts->banner);

    if (parts->prev && parts->prev_len) {
        size_t take = parts->prev_len;
        uint64_t dropped = parts->prev_dropped;

        if (take > parts->prev_max) {
            dropped += take - parts->prev_max;
            take = parts->prev_max;
        }
        put_str(&o, "==== previous boot ");
        put_u64(&o, parts->prev_seq);
        put_str(&o, " (recovered from RAM after the reset) ====\n");
        /* Keep room for the note below and for this boot's header line. */
        size_t room =
            o.max - o.len > cur_header_room + 64 ? o.max - o.len - cur_header_room - 64 : 0;
        if (take > room) {
            dropped += take - room;
            take = room;
        }
        if (dropped) {
            put_str(&o, "[... ");
            put_u64(&o, dropped);
            put_str(&o, " earlier bytes not kept ...]\n");
        }
        put(&o, parts->prev + parts->prev_len - take, take);
        if (o.len && o.p[o.len - 1] != '\n')
            put_str(&o, "\n");
    }

    if (parts->cur) {
        uint64_t stored = parts->cur->hdr ? parts->cur->hdr->head : 0;
        size_t header_end, room, take;
        uint64_t dropped;

        put_str(&o, "==== this boot ");
        put_u64(&o, parts->cur_seq);
        put_str(&o, " ====\n");
        header_end = o.len;
        room = o.max - o.len;
        /* Leave space for the "dropped" note when the tail will not fit. */
        if (stored > room && room > 64)
            room -= 64;
        take = hv_j613_logring_tail(parts->cur, o.p + o.len, room, &dropped);
        if (dropped && o.max - header_end - take >= 64) {
            /* Insert the note before the tail. */
            char note[64];
            struct out_buf n = {note, 0, sizeof(note)};

            put_str(&n, "[... ");
            put_u64(&n, dropped);
            put_str(&n, " earlier bytes not kept ...]\n");
            memmove(o.p + header_end + n.len, o.p + header_end, take);
            memcpy(o.p + header_end, note, n.len);
            o.len += n.len;
        }
        hv_j613_log_sanitize(o.p + o.len, take);
        o.len += take;
    }
    return o.len;
}
