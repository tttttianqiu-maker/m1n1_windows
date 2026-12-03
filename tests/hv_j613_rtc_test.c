#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/hv_j613_rtc.h"

#include "../src/hv_adt_edit.h"

#define DAY 86400LL

static int64_t utc(int64_t y, unsigned mo, unsigned d, unsigned h, unsigned mi, unsigned s)
{
    return hv_j613_days_from_civil(y, mo, d) * DAY + h * 3600 + mi * 60 + s;
}

static bool clock_ok(const char *s, struct hv_j613_clock_setting *c)
{
    return hv_j613_clock_parse(s, strlen(s), c);
}

static bool tz_ok(const char *s, struct hv_j613_tz *tz)
{
    return hv_j613_tz_parse(s, strlen(s), tz);
}

static void test_calendar(void)
{
    int64_t y;
    unsigned m, d;

    assert(hv_j613_days_from_civil(1970, 1, 1) == 0);
    assert(hv_j613_days_from_civil(2000, 3, 1) == 11017);
    assert(hv_j613_days_from_civil(2024, 2, 29) == 19782);
    assert(hv_j613_days_from_civil(1969, 12, 31) == -1);
    assert(utc(2020, 1, 1, 0, 0, 0) == HV_J613_WALL_MIN);
    assert(utc(2100, 1, 1, 0, 0, 0) == HV_J613_WALL_MAX);
    for (int64_t z = -800; z < 60000; z += 7) {
        hv_j613_civil_from_days(z, &y, &m, &d);
        assert(hv_j613_days_from_civil(y, m, d) == z);
    }
    hv_j613_civil_from_days(19782, &y, &m, &d);
    assert(y == 2024 && m == 2 && d == 29);
}

/* tools/j613/guest_clock.py parse_setting() + wall_seconds() */
static void test_clock_setting(void)
{
    struct hv_j613_clock_setting c;

    assert(clock_ok("on", &c) && c.mode == HV_J613_CLOCK_ON);
    assert(clock_ok("ON", &c) && clock_ok("real", &c) && clock_ok("host", &c) &&
           c.mode == HV_J613_CLOCK_ON);
    assert(clock_ok("off", &c) && c.mode == HV_J613_CLOCK_OFF);
    assert(clock_ok("OFF", &c) && c.mode == HV_J613_CLOCK_OFF);
    assert(clock_ok("2024-04-02", &c) && c.mode == HV_J613_CLOCK_FIXED &&
           c.fixed_local == utc(2024, 4, 2, 12, 0, 0));
    assert(clock_ok("2024-04-02T08:30", &c) && c.fixed_local == utc(2024, 4, 2, 8, 30, 0));
    assert(clock_ok("2024-04-02t08:30", &c) && clock_ok("2024-04-02 08:30", &c));
    assert(clock_ok("2024-02-29", &c) && clock_ok("2000-02-29", &c));
    static const char *const bad[] = {
        "",
        "yesterday",
        "2024-13-01",
        "2024-02-30",
        "2023-02-29",
        "1900-02-29",
        "2024-4-2",
        "2024-04-02T24:00",
        "2024-04-02T08:60",
        "2024-04-02T8:30",
        "2024-04-02T08:30:00",
        "2024/04/02",
        "0000-01-01",
        "2024-00-10",
        "2024-04-00",
        "+024-04-02",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        assert(!clock_ok(bad[i], &c));
}

static void test_tz_parse(void)
{
    struct hv_j613_tz tz;

    /* W. Europe Standard Time (oobe-unattend.xml) = tzdata Europe/Berlin */
    assert(tz_ok("CET-1CEST,M3.5.0,M10.5.0/3", &tz));
    assert(tz.set && tz.has_dst && tz.std_offset == 3600 && tz.dst_offset == 7200);
    assert(tz.start.month == 3 && tz.start.week == 5 && tz.start.wday == 0 &&
           tz.start.time == 7200);
    assert(tz.end.month == 10 && tz.end.week == 5 && tz.end.time == 10800);
    assert(tz_ok("UTC0", &tz) && !tz.has_dst && tz.std_offset == 0);
    assert(tz_ok("IST-5:30", &tz) && tz.std_offset == 19800);
    assert(tz_ok("<+0530>-05:30", &tz) && tz.std_offset == 19800);
    assert(tz_ok("<-03>3", &tz) && tz.std_offset == -10800);
    assert(tz_ok("EST5EDT,M3.2.0,M11.1.0", &tz) && tz.std_offset == -18000 &&
           tz.dst_offset == -14400 && tz.start.time == 7200);
    assert(tz_ok("EST+5EDT4,M3.2.0/2:00:00,M11.1.0/02", &tz) && tz.dst_offset == -14400);
    assert(tz_ok("NST3:30NDT,M3.2.0,M11.1.0", &tz) && tz.std_offset == -12600 &&
           tz.dst_offset == -9000);
    assert(tz_ok("AEST-10AEDT,M10.1.0,M4.1.0/3", &tz) && tz.std_offset == 36000);
    assert(tz_ok("<-02>2<-01>,M3.5.0/-1,M10.5.0/0", &tz) && tz.start.time == -3600);
    assert(tz_ok("XXX0YYY,M3.5.0/167,M10.5.0", &tz) && tz.start.time == 167 * 3600);
    static const char *const bad[] = {
        "",
        "CET",
        "CE-1",
        "CET-1CEST", /* DST without rules */
        "CET-25",
        "CET-1:60",
        "CET-1CEST,J60,J300", /* Jn: not supported */
        "CET-1CEST,60,300",
        "CET-1CEST,M3.5.0",
        "CET-1CEST,M13.5.0,M10.5.0",
        "CET-1CEST,M0.5.0,M10.5.0",
        "CET-1CEST,M3.6.0,M10.5.0",
        "CET-1CEST,M3.0.0,M10.5.0",
        "CET-1CEST,M3.5.7,M10.5.0",
        "CET-1CEST,M3.5.0,M10.5.0/168",
        "CET-1CEST,M3.5.0,M10.5.0/3x",
        "CET-1 ",
        "Europe/Berlin",
        "<AB>1",
        "<A B>1",
        "<ABC1",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        assert(!tz_ok(bad[i], &tz));

    assert(hv_j613_tz_parse_minutes("60", 2, &tz) && tz.set && tz.std_offset == 3600);
    assert(hv_j613_tz_parse_minutes("+330", 4, &tz) && tz.std_offset == 19800);
    assert(hv_j613_tz_parse_minutes("-720", 4, &tz) && tz.std_offset == -43200);
    assert(hv_j613_tz_parse_minutes("840", 3, &tz) && tz.std_offset == 50400);
    assert(hv_j613_tz_parse_minutes("0", 1, &tz) && tz.set && tz.std_offset == 0);
    assert(!hv_j613_tz_parse_minutes("841", 3, &tz));
    assert(!hv_j613_tz_parse_minutes("-721", 4, &tz));
    assert(!hv_j613_tz_parse_minutes("", 0, &tz));
    assert(!hv_j613_tz_parse_minutes("-", 1, &tz));
    assert(!hv_j613_tz_parse_minutes("1.5", 3, &tz));
    assert(!hv_j613_tz_parse_minutes("00060", 5, &tz));
}

static void test_tz_offset(void)
{
    struct hv_j613_tz tz = {0};

    assert(hv_j613_tz_offset_at(&tz, 1795000000) == 0); /* no zone: UTC */
    assert(hv_j613_tz_offset_at(NULL, 1795000000) == 0);

    /* Europe/Berlin 2026: CEST from 03-29 01:00 UTC to 10-25 01:00 UTC */
    assert(tz_ok("CET-1CEST,M3.5.0,M10.5.0/3", &tz));
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 1, 15, 12, 0, 0)) == 3600);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 3, 29, 0, 59, 59)) == 3600);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 3, 29, 1, 0, 0)) == 7200);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 10, 25, 0, 59, 59)) == 7200);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 10, 25, 1, 0, 0)) == 3600);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 12, 31, 23, 30, 0)) == 3600);
    /* 2027: 03-28 and 10-31 */
    assert(hv_j613_tz_offset_at(&tz, utc(2027, 3, 28, 0, 59, 59)) == 3600);
    assert(hv_j613_tz_offset_at(&tz, utc(2027, 3, 28, 1, 0, 0)) == 7200);
    assert(hv_j613_tz_offset_at(&tz, utc(2027, 10, 31, 1, 0, 0)) == 3600);

    /* America/New_York 2026: EDT from 03-08 07:00 UTC to 11-01 06:00 UTC */
    assert(tz_ok("EST5EDT,M3.2.0,M11.1.0", &tz));
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 3, 8, 6, 59, 59)) == -18000);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 3, 8, 7, 0, 0)) == -14400);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 11, 1, 5, 59, 59)) == -14400);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 11, 1, 6, 0, 0)) == -18000);

    /* Australia/Sydney (southern): AEDT until 04-04 16:00 UTC, again from 10-03 16:00 UTC */
    assert(tz_ok("AEST-10AEDT,M10.1.0,M4.1.0/3", &tz));
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 1, 10, 0, 0, 0)) == 39600);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 4, 4, 15, 59, 59)) == 39600);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 4, 4, 16, 0, 0)) == 36000);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 10, 3, 15, 59, 59)) == 36000);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 10, 3, 16, 0, 0)) == 39600);
    assert(hv_j613_tz_offset_at(&tz, utc(2026, 12, 31, 14, 0, 0)) == 39600);
}

static void put48(uint8_t out[6], uint64_t v)
{
    for (int i = 0; i < 6; i++)
        out[i] = (uint8_t)(v >> (8 * i));
}

/* Linux drivers/rtc/rtc-macsmc.c macsmc_rtc_get_time() */
static void test_rtc_decode(void)
{
    const uint64_t mask = (1ULL << 48) - 1;
    uint8_t clkm[6], off[6];
    int64_t secs;
    uint32_t frac;
    uint64_t ticks = (1795000000ULL << 15) | 0x1234;

    put48(clkm, 0x123456789aULL);
    put48(off, (ticks - 0x123456789aULL) & mask);
    hv_j613_rtc_decode(clkm, off, &secs, &frac);
    assert(secs == 1795000000 && frac == 0x1234);

    /* ctr + off carries past bit 47: only the low 48 bits count */
    put48(clkm, 0xfffff0000000ULL);
    put48(off, (ticks - 0xfffff0000000ULL) & mask);
    hv_j613_rtc_decode(clkm, off, &secs, &frac);
    assert(secs == 1795000000 && frac == 0x1234);

    /* sign extension from 48 bits, arithmetic (floor) shift */
    put48(clkm, 0);
    put48(off, (uint64_t)(-(5LL * 32768) - 1) & mask);
    hv_j613_rtc_decode(clkm, off, &secs, &frac);
    assert(secs == -6 && frac == 32767);
    put48(off, mask); /* -1 tick */
    hv_j613_rtc_decode(clkm, off, &secs, &frac);
    assert(secs == -1 && frac == 32767);
    put48(off, 0);
    hv_j613_rtc_decode(clkm, off, &secs, &frac);
    assert(secs == 0 && frac == 0);
}

static void test_compute(void)
{
    struct hv_j613_clock_setting on = {.mode = HV_J613_CLOCK_ON};
    struct hv_j613_clock_setting off = {.mode = HV_J613_CLOCK_OFF};
    struct hv_j613_clock_setting fixed;
    struct hv_j613_tz utc0 = {0}, cet;
    struct hv_j613_wall_clock w;
    const uint64_t freq = 24000000;
    struct hv_j613_rtc_sample s = {
        .utc = utc(2026, 7, 1, 10, 0, 0), .frac = 16384, .cntpct = 0x100000000ULL};

    assert(tz_ok("CET-1CEST,M3.5.0,M10.5.0/3", &cet));
    assert(hv_j613_clock_compute(&off, &cet, &s, 5, freq, &w) == HV_J613_CLOCK_STATUS_OFF);

    /* clock=on: local time, counter at the start of the second (half a second back) */
    assert(hv_j613_clock_compute(&on, &cet, &s, 5, freq, &w) == HV_J613_CLOCK_SET);
    assert(w.seconds == (uint64_t)s.utc + 7200 && w.utc_offset == 7200);
    assert(w.counter == 0x100000000ULL - freq / 2);
    assert(hv_j613_clock_compute(&on, &utc0, &s, 5, freq, &w) == HV_J613_CLOCK_SET &&
           w.seconds == (uint64_t)s.utc && w.utc_offset == 0);
    assert(hv_j613_clock_compute(NULL, &utc0, &s, 5, freq, &w) == HV_J613_CLOCK_SET);
    /* no counter frequency or a counter too small: no adjustment */
    assert(hv_j613_clock_compute(&on, &utc0, &s, 5, 0, &w) == HV_J613_CLOCK_SET &&
           w.counter == s.cntpct);
    struct hv_j613_rtc_sample early = s;
    early.cntpct = 1000;
    assert(hv_j613_clock_compute(&on, &utc0, &early, 5, freq, &w) == HV_J613_CLOCK_SET &&
           w.counter == 1000);

    /* failed or implausible RTC: no property */
    assert(hv_j613_clock_compute(&on, &cet, NULL, 5, freq, &w) == HV_J613_CLOCK_RTC_FAILED);
    struct hv_j613_rtc_sample bad = s;
    bad.utc = HV_J613_WALL_MIN - 1;
    assert(hv_j613_clock_compute(&on, &cet, &bad, 5, freq, &w) == HV_J613_CLOCK_RTC_IMPLAUSIBLE);
    bad.utc = HV_J613_WALL_MAX;
    assert(hv_j613_clock_compute(&on, &cet, &bad, 5, freq, &w) == HV_J613_CLOCK_RTC_IMPLAUSIBLE);
    bad.utc = 0; /* a reset RTC reads 1970 */
    assert(hv_j613_clock_compute(&on, &cet, &bad, 5, freq, &w) == HV_J613_CLOCK_RTC_IMPLAUSIBLE);
    bad = s;
    bad.frac = 32768;
    assert(hv_j613_clock_compute(&on, &cet, &bad, 5, freq, &w) == HV_J613_CLOCK_RTC_IMPLAUSIBLE);
    /* plausible UTC, but the local time leaves Mu's window */
    bad = s;
    bad.utc = HV_J613_WALL_MAX - 60;
    assert(hv_j613_clock_compute(&on, &cet, &bad, 5, freq, &w) == HV_J613_CLOCK_OUT_OF_RANGE);
    assert(hv_j613_clock_compute(&on, &utc0, &bad, 5, freq, &w) == HV_J613_CLOCK_SET);

    /* fixed start: the local date as given, counted from now; RTC not needed */
    assert(clock_ok("2024-04-02T08:30", &fixed));
    assert(hv_j613_clock_compute(&fixed, &cet, NULL, 0x777, freq, &w) == HV_J613_CLOCK_SET);
    assert(w.seconds == (uint64_t)utc(2024, 4, 2, 8, 30, 0) && w.counter == 0x777 &&
           w.utc_offset == 0);
    assert(clock_ok("2019-06-01", &fixed));
    assert(hv_j613_clock_compute(&fixed, &cet, &s, 1, freq, &w) == HV_J613_CLOCK_OUT_OF_RANGE);
    assert(clock_ok("2100-01-01T00:00", &fixed));
    assert(hv_j613_clock_compute(&fixed, &cet, &s, 1, freq, &w) == HV_J613_CLOCK_OUT_OF_RANGE);
    assert(clock_ok("2099-12-31T23:59", &fixed));
    assert(hv_j613_clock_compute(&fixed, &cet, &s, 1, freq, &w) == HV_J613_CLOCK_SET);

    for (int st = HV_J613_CLOCK_SET; st <= HV_J613_CLOCK_OUT_OF_RANGE; st++)
        assert(strcmp(hv_j613_clock_status_name(st), "unknown") != 0);
}

/* Tiny ADT: device-tree { chosen {} } */
static uint32_t build(uint8_t *tree)
{
    uint32_t used = 0;
    const struct {
        const char *name;
        uint32_t children;
    } nodes[] = {{"device-tree", 1}, {"chosen", 0}};

    for (int i = 0; i < 2; i++) {
        uint32_t props = 1, len = (uint32_t)strlen(nodes[i].name) + 1;

        memcpy(tree + used, &props, 4);
        memcpy(tree + used + 4, &nodes[i].children, 4);
        used += 8;
        memset(tree + used, 0, 36 + ((len + 3) & ~3u));
        memcpy(tree + used, "name", 4);
        memcpy(tree + used + 32, &len, 4);
        memcpy(tree + used + 36, nodes[i].name, len);
        used += 36 + ((len + 3) & ~3u);
    }
    return used;
}

static void test_adt(void)
{
    static uint8_t tree[512];
    struct hv_adt_edit ed;
    struct hv_j613_wall_clock w = {.seconds = 1794000000, .counter = 0x123456789aULL};
    uint32_t size = build(tree), len = 0;
    const uint8_t *v;

    assert(hv_adt_edit_init(&ed, tree, size, sizeof(tree)));
    assert(hv_j613_adt_set_wall_clock(&ed, &w));
    v = hv_adt_edit_getprop(&ed, hv_adt_edit_find(&ed, "/chosen", NULL), "wom-wall-clock", &len);
    assert(v && len == 16);
    /* struct.pack("<QQ", seconds, counter) */
    static const uint8_t expect[16] = {0x80, 0x44, 0xee, 0x6a, 0,    0, 0, 0,
                                       0x9a, 0x78, 0x56, 0x34, 0x12, 0, 0, 0};
    assert(memcmp(v, expect, 16) == 0);
    assert(ed.size == size + 36 + 16);

    /* setting it again replaces it */
    w.seconds++;
    assert(hv_j613_adt_set_wall_clock(&ed, &w) && ed.size == size + 52);

    /* no room: tree unchanged */
    size = build(tree);
    assert(hv_adt_edit_init(&ed, tree, size, size + 51));
    assert(!hv_j613_adt_set_wall_clock(&ed, &w) && ed.size == size);
    assert(
        !hv_adt_edit_getprop(&ed, hv_adt_edit_find(&ed, "/chosen", NULL), "wom-wall-clock", &len));
    assert(!hv_j613_adt_set_wall_clock(NULL, &w) && !hv_j613_adt_set_wall_clock(&ed, NULL));
}

int main(void)
{
    test_calendar();
    test_clock_setting();
    test_tz_parse();
    test_tz_offset();
    test_rtc_decode();
    test_compute();
    test_adt();
    puts("hv_j613_rtc_test: ok");
    return 0;
}
