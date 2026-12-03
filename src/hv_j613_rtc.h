/* SPDX-License-Identifier: MIT */

#ifndef HV_J613_RTC_H
#define HV_J613_RTC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hv_adt_edit.h"

/*
 * Standalone J613 wall clock: what run_uefi.py hands Mu as ADT /chosen
 * "wom-wall-clock" (tools/j613/guest_clock.py), computed from the Air's own
 * RTC instead of the Hackintosh's clock. Pure, host-tested parts; the SMC and
 * SPMI reads are in hv_j613_rtc_hw.c.
 *
 * RTC (Linux drivers/rtc/rtc-macsmc.c, macsmc_rtc_get_time()):
 *   seconds since 1970 UTC = sign_extend64(CLKM + rtc_offset, 47) >> 15
 * where CLKM is a 6-byte SMC key (48-bit counter at 32768 Hz) and rtc_offset
 * is the 6-byte "rtc_offset" NVMEM cell in the primary PMU, read over SPMI
 * (drivers/nvmem/apple-spmi-nvmem.c).
 *
 * Property (Mu AppleSiliconPkg VirtualRealTimeClockLib): two little-endian
 * u64, local seconds since 1970 (the local wall time read as UTC; Windows
 * keeps the RTC in local time) and CNTPCT at that moment. Mu ignores values
 * outside [2020-01-01, 2100-01-01).
 *
 * Config (m1n1/j613-standalone.conf, parsed by hv_j613_config.c):
 *   clock=on|off|YYYY-MM-DD[THH:MM]   guest_clock.py semantics (default on)
 *   tz=<POSIX TZ>                     e.g. CET-1CEST,M3.5.0,M10.5.0/3
 *   utc_offset_minutes=N              fixed offset east of UTC, -720..840
 */

#define HV_J613_RTC_BYTES     6u          /* rtc-macsmc.c RTC_BYTES */
#define HV_J613_RTC_SEC_SHIFT 15u         /* rtc-macsmc.c RTC_SEC_SHIFT: 32768 Hz */
#define HV_J613_RTC_SMC_KEY   0x434c4b4du /* SMC_KEY(CLKM) */

#define HV_J613_WALL_MIN 1577836800LL /* 2020-01-01, guest_clock.py MU_MIN */
#define HV_J613_WALL_MAX 4102444800LL /* 2100-01-01, guest_clock.py MU_MAX */

#define HV_J613_UTC_OFFSET_MIN_MINUTES (-720)
#define HV_J613_UTC_OFFSET_MAX_MINUTES 840

enum hv_j613_clock_mode {
    HV_J613_CLOCK_ON = 0, /* the RTC (default, as a missing firmware/clock) */
    HV_J613_CLOCK_OFF,    /* no property: Mu's old 2019-01 clock */
    HV_J613_CLOCK_FIXED,  /* a fixed local start time */
};

struct hv_j613_clock_setting {
    enum hv_j613_clock_mode mode;
    int64_t fixed_local; /* FIXED: local wall time as seconds since 1970 */
};

/* POSIX TZ transition rule Mm.w.d[/time]: week 5 = last; wday 0 = Sunday. */
struct hv_j613_tz_rule {
    uint8_t month, week, wday;
    int32_t time; /* seconds after local midnight (may be negative or > 24h) */
};

struct hv_j613_tz {
    bool set; /* tz= or utc_offset_minutes= given; else UTC */
    bool has_dst;
    int32_t std_offset; /* seconds east of UTC: local = UTC + offset */
    int32_t dst_offset;
    struct hv_j613_tz_rule start; /* in standard local time */
    struct hv_j613_tz_rule end;   /* in daylight local time */
};

/* Value parsers for the config (not NUL-terminated; strict, false = invalid). */
bool hv_j613_clock_parse(const char *s, size_t n, struct hv_j613_clock_setting *out);
/* Subset of POSIX TZ: std offset [dst [offset] ,Mm.w.d[/time],Mm.w.d[/time]]. */
bool hv_j613_tz_parse(const char *s, size_t n, struct hv_j613_tz *out);
bool hv_j613_tz_parse_minutes(const char *s, size_t n, struct hv_j613_tz *out);

/* Proleptic Gregorian calendar (days since 1970-01-01). */
int64_t hv_j613_days_from_civil(int64_t year, unsigned month, unsigned day);
void hv_j613_civil_from_days(int64_t days, int64_t *year, unsigned *month, unsigned *day);

/* Seconds east of UTC in effect at utc (0 when no zone is set). */
int32_t hv_j613_tz_offset_at(const struct hv_j613_tz *tz, int64_t utc);

/* rtc-macsmc.c arithmetic on the raw little-endian CLKM and rtc_offset bytes:
 * UTC seconds (floor) and the 1/32768 s past that second. */
void hv_j613_rtc_decode(const uint8_t clkm[HV_J613_RTC_BYTES],
                        const uint8_t offset[HV_J613_RTC_BYTES], int64_t *utc, uint32_t *frac);

struct hv_j613_rtc_sample {
    int64_t utc;
    uint32_t frac;   /* 1/32768 s */
    uint64_t cntpct; /* CNTPCT read right after CLKM */
};

enum hv_j613_clock_status {
    HV_J613_CLOCK_SET = 0,
    HV_J613_CLOCK_STATUS_OFF,      /* clock=off */
    HV_J613_CLOCK_RTC_FAILED,      /* no RTC reading */
    HV_J613_CLOCK_RTC_IMPLAUSIBLE, /* RTC before 2020 or from 2100 */
    HV_J613_CLOCK_OUT_OF_RANGE,    /* local / fixed time outside Mu's window */
};

struct hv_j613_wall_clock {
    uint64_t seconds;   /* local seconds since 1970 */
    uint64_t counter;   /* CNTPCT at the start of that second */
    int32_t utc_offset; /* seconds east of UTC applied (ON only) */
};

/* The "wom-wall-clock" value for a setting. rtc is NULL when the read failed
 * (ignored unless mode is ON); cntpct is used for FIXED. */
enum hv_j613_clock_status hv_j613_clock_compute(const struct hv_j613_clock_setting *setting,
                                                const struct hv_j613_tz *tz,
                                                const struct hv_j613_rtc_sample *rtc,
                                                uint64_t cntpct, uint64_t cntfrq,
                                                struct hv_j613_wall_clock *out);
const char *hv_j613_clock_status_name(enum hv_j613_clock_status status);

/* /chosen "wom-wall-clock" = {seconds, counter}; false (tree unchanged) if
 * there is no /chosen or no room in the window. */
bool hv_j613_adt_set_wall_clock(struct hv_adt_edit *ed, const struct hv_j613_wall_clock *clock);

/* Hardware (hv_j613_rtc_hw.c): read the RTC if clock=on, set the property in
 * the guest ADT copy and log the outcome ("Standalone J613: clock: ...").
 * Never fails the launch: without a plausible time the property is left out
 * and Mu keeps its 2019-01 default, as with `j613 clock off`. */
void hv_j613_wall_clock_apply(struct hv_adt_edit *ed, const struct hv_j613_clock_setting *clock,
                              const struct hv_j613_tz *tz);

#endif
