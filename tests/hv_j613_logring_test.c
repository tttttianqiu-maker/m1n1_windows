#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/hv_j613_logring.h"

#define HDR sizeof(struct hv_j613_logring_header)

static size_t cleaned_bytes;
static size_t cleaned_calls;

static void count_clean(const void *addr, size_t length)
{
    (void)addr;
    cleaned_bytes += length;
    cleaned_calls++;
}

static void test_format_and_valid(void)
{
    static uint64_t mem64[(HDR + 64) / 8];
    char *mem = (char *)mem64;
    struct hv_j613_logring ring;

    memset(mem, 0xa5, sizeof(mem64));
    assert(!hv_j613_logring_valid(mem, sizeof(mem64)));
    assert(!hv_j613_logring_format(&ring, mem, HDR, 1, NULL)); /* no data byte */
    cleaned_calls = cleaned_bytes = 0;
    assert(hv_j613_logring_format(&ring, mem, sizeof(mem64), 7, count_clean));
    assert(cleaned_calls == 1 && cleaned_bytes == HDR);
    assert(ring.size == 64 && ring.hdr->head == 0 && ring.hdr->boot_seq == 7);
    assert(memcmp(mem, "J613LOG1", 8) == 0); /* readable in a hexdump */
    assert(hv_j613_logring_valid(mem, sizeof(mem64)));
    /* Another region size, a changed field or a stale check: not valid. */
    assert(!hv_j613_logring_valid(mem, sizeof(mem64) - 8));
    ring.hdr->boot_seq = 8;
    assert(!hv_j613_logring_valid(mem, sizeof(mem64)));
    ring.hdr->boot_seq = 7;
    ring.hdr->data_size++;
    assert(!hv_j613_logring_valid(mem, sizeof(mem64)));
    ring.hdr->data_size--;
    /* head is not covered by the check: any value is a valid position. */
    ring.hdr->head = 0xffffffffffffull;
    assert(hv_j613_logring_valid(mem, sizeof(mem64)));
    assert(!hv_j613_logring_valid(NULL, sizeof(mem64)));
}

static void test_write_wrap_tail(void)
{
    static uint64_t mem64[(HDR + 16) / 8];
    struct hv_j613_logring ring;
    char out[64];
    uint64_t dropped;
    size_t n;

    assert(hv_j613_logring_format(&ring, mem64, sizeof(mem64), 1, NULL));
    assert(hv_j613_logring_tail(&ring, out, sizeof(out), &dropped) == 0 && dropped == 0);

    hv_j613_logring_write(&ring, "hello ", 6, NULL);
    n = hv_j613_logring_tail(&ring, out, sizeof(out), &dropped);
    assert(n == 6 && dropped == 0 && memcmp(out, "hello ", 6) == 0);

    cleaned_calls = cleaned_bytes = 0;
    hv_j613_logring_write(&ring, "world, wrap!", 12, count_clean); /* 18 > 16: wraps */
    assert(cleaned_calls == 3 && cleaned_bytes == 12 + 8);         /* two data spans + head */
    n = hv_j613_logring_tail(&ring, out, sizeof(out), &dropped);
    assert(n == 16 && dropped == 2 && memcmp(out, "llo world, wrap!", 16) == 0);

    /* Bounded tail: newest bytes only. */
    n = hv_j613_logring_tail(&ring, out, 5, &dropped);
    assert(n == 5 && dropped == 13 && memcmp(out, "wrap!", 5) == 0);

    /* A write larger than the ring keeps only its newest bytes. */
    hv_j613_logring_write(&ring, "0123456789abcdefghijXYZ", 23, NULL);
    n = hv_j613_logring_tail(&ring, out, sizeof(out), &dropped);
    assert(n == 16 && memcmp(out, "456789abcdefghijXYZ" + 3, 16) == 0);
    assert(ring.hdr->head == 18 + 23 && dropped == 18 + 23 - 16);

    /* NULL/empty writes change nothing. */
    hv_j613_logring_write(&ring, NULL, 3, NULL);
    hv_j613_logring_write(&ring, "x", 0, NULL);
    assert(ring.hdr->head == 41);
}

static void test_recover(void)
{
    static uint64_t mem64[(HDR + 32) / 8];
    struct hv_j613_logring ring;
    char out[64];
    uint64_t seq, dropped;
    size_t n;

    /* Random DRAM after a cold boot: nothing recovered. */
    memset(mem64, 0x5a, sizeof(mem64));
    n = hv_j613_logring_recover(mem64, sizeof(mem64), out, sizeof(out), &seq, &dropped);
    assert(n == 0 && seq == 0 && dropped == 0);

    assert(hv_j613_logring_format(&ring, mem64, sizeof(mem64), 41, NULL));
    hv_j613_logring_write(&ring, "boot\x01\xff ok\n", 10, NULL);
    n = hv_j613_logring_recover(mem64, sizeof(mem64), out, sizeof(out), &seq, &dropped);
    assert(n == 10 && seq == 41 && dropped == 0 && memcmp(out, "boot?? ok\n", 10) == 0);
    n = hv_j613_logring_recover(mem64, sizeof(mem64), out, 3, &seq, &dropped);
    assert(n == 3 && dropped == 7 && memcmp(out, "ok\n", 3) == 0);

    /* A huge head (garbage that passed the check) stays inside the region. */
    ring.hdr->head = 0xfffffffffffffff0ull;
    n = hv_j613_logring_recover(mem64, sizeof(mem64), out, sizeof(out), &seq, &dropped);
    assert(n == 32 && dropped == 0xfffffffffffffff0ull - 32);
}

static void test_place(void)
{
    const uint64_t below = 0x10050000000ull, size = 0x40000;
    struct hv_j613_log_range busy[3];
    uint64_t base;

    assert(hv_j613_log_place(below, size, 0x10000000000ull, 0x10001000000ull, NULL, 0, &base));
    assert(base == below - size);
    /* Unaligned below: rounded down to 16 KiB. */
    assert(hv_j613_log_place(below + 0x123, size, 0, 0, NULL, 0, &base) && base == below - size);
    /* The heap or the RAM floor already reaches it. */
    assert(!hv_j613_log_place(below, size, 0, below - size + 1, NULL, 0, &base));
    assert(!hv_j613_log_place(below, size, below - 0x10000, 0, NULL, 0, &base));
    assert(!hv_j613_log_place(0x1000, size, 0, 0, NULL, 0, &base));
    assert(!hv_j613_log_place(below, 0, 0, 0, NULL, 0, &base));

    /* Busy ranges (boot framebuffer, memory-map, carveouts) push it down. */
    busy[0] = (struct hv_j613_log_range){below - 0x10000, 0x8000};
    busy[1] = (struct hv_j613_log_range){below - 0x80000, 0x40000};
    busy[2] = (struct hv_j613_log_range){0, 0}; /* empty: ignored */
    assert(hv_j613_log_place(below, size, 0, 0, busy, 3, &base));
    assert(base == below - 0xc0000); /* moved below both, in two passes */
    assert(base + size <= busy[1].base);
    /* ... but never below the heap. */
    assert(!hv_j613_log_place(below, size, 0, below - 0xc0000 + 0x4000, busy, 3, &base));
    busy[0] = (struct hv_j613_log_range){0x10, 0x10};
    assert(!hv_j613_log_place(0x40000, size, 0, 0, busy, 1, &base));
}

static void test_compose(void)
{
    static uint64_t mem64[(HDR + 4096) / 8];
    struct hv_j613_logring ring;
    static char big[8192];
    char out[600];
    size_t n;

    assert(hv_j613_logring_format(&ring, mem64, sizeof(mem64), 5, NULL));
    hv_j613_logring_write(&ring, "line 1\nline 2\n", 14, NULL);

    struct hv_j613_log_parts parts = {
        .banner = "BANNER\n",
        .prev = "old\x07 crash\n",
        .prev_len = 11,
        .prev_seq = 4,
        .prev_max = 1024,
        .cur = &ring,
        .cur_seq = 5,
    };
    n = hv_j613_log_compose(out, sizeof(out), &parts);
    const char expect[] = "BANNER\n"
                          "==== previous boot 4 (recovered from RAM after the reset) ====\n"
                          "old\x07 crash\n"
                          "==== this boot 5 ====\n"
                          "line 1\nline 2\n";
    assert(n == sizeof(expect) - 1 && memcmp(out, expect, n) == 0);

    /* No previous boot: no section for it. */
    parts.prev = NULL;
    n = hv_j613_log_compose(out, sizeof(out), &parts);
    assert(n == 7 + 22 + 14 && memcmp(out + 7, "==== this boot 5 ====\nline 1", 28) == 0);

    /* Over the bound: never more than max, newest bytes kept, notes added. */
    for (size_t i = 0; i < sizeof(big); i++)
        big[i] = (char)('a' + i % 26);
    big[sizeof(big) - 1] = 'Z';
    hv_j613_logring_write(&ring, big, sizeof(big), NULL);
    parts.prev = big;
    parts.prev_len = sizeof(big);
    parts.prev_max = 100;
    n = hv_j613_log_compose(out, sizeof(out), &parts);
    assert(n <= sizeof(out));
    assert(strstr(out, "earlier bytes not kept") != NULL);
    assert(out[n - 1] == 'Z'); /* the newest byte of this boot is last */
    /* The previous boot is cut to prev_max and its dropped count is exact. */
    char *prev_note = strstr(out, "[... 8092 earlier bytes not kept ...]\n");
    assert(prev_note != NULL);
    assert(memcmp(prev_note + 38 + 99, "Z\n==== this boot 5 ====\n[... ", 29) == 0);

    /* Tiny and degenerate buffers. */
    for (size_t max = 0; max < 200; max++) {
        char small[200];
        memset(small, 0x7f, sizeof(small));
        n = hv_j613_log_compose(small, max, &parts);
        assert(n <= max);
        for (size_t i = max; i < sizeof(small); i++)
            assert(small[i] == 0x7f);
    }
    assert(hv_j613_log_compose(NULL, 10, &parts) == 0);
    assert(hv_j613_log_compose(out, sizeof(out), NULL) == 0);

    /* The file bound the ESP writer enforces holds the default sections. */
    static char file[HV_J613_LOG_FILE_MAX];
    static uint64_t ring_mem[(HDR + HV_J613_LOG_FILE_MAX) / 8];
    static char prev[96 * 1024];
    struct hv_j613_logring full;
    memset(prev, 'p', sizeof(prev));
    assert(hv_j613_logring_format(&full, ring_mem, sizeof(ring_mem), 9, NULL));
    for (int i = 0; i < 40; i++)
        hv_j613_logring_write(&full, big, sizeof(big), NULL);
    parts = (struct hv_j613_log_parts){"B\n", prev, sizeof(prev), 8, 0, sizeof(prev), &full, 9};
    n = hv_j613_log_compose(file, sizeof(file), &parts);
    assert(n <= sizeof(file) && n > sizeof(file) - 64 && file[n - 1] == 'Z');
}

int main(void)
{
    test_format_and_valid();
    test_write_wrap_tail();
    test_recover();
    test_place();
    test_compose();
    puts("hv_j613_logring_test: ok");
    return 0;
}
