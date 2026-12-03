/* SPDX-License-Identifier: MIT */

#include <string.h>

#include "hv_j613_rtc.h"

#define SECONDS_PER_DAY 86400

static int64_t floor_div(int64_t a, int64_t b)
{
    int64_t q = a / b;

    if ((a % b) && ((a < 0) != (b < 0)))
        q--;
    return q;
}

/* Howard Hinnant, "chrono-Compatible Low-Level Date Algorithms". */
int64_t hv_j613_days_from_civil(int64_t y, unsigned m, unsigned d)
{
    int64_t era, yoe, doy, doe;

    y -= m <= 2;
    era = floor_div(y, 400);
    yoe = y - era * 400;
    doy = (153 * (int64_t)(m > 2 ? m - 3 : m + 9) + 2) / 5 + (int64_t)d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void hv_j613_civil_from_days(int64_t z, int64_t *year, unsigned *month, unsigned *day)
{
    int64_t era, doe, yoe, y, doy, mp;

    z += 719468;
    era = floor_div(z, 146097);
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *day = (unsigned)(doy - (153 * mp + 2) / 5 + 1);
    *month = (unsigned)(mp < 10 ? mp + 3 : mp - 9);
    *year = y + (*month <= 2);
}

static unsigned days_in_month(int64_t y, unsigned m)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;

    return m == 2 && leap ? 29 : days[m - 1];
}

/* ---- value parsers ---- */

static bool digits(const char *s, size_t n, uint32_t *out)
{
    uint32_t v = 0;

    if (!n || n > 9)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return false;
        v = v * 10 + (uint32_t)(s[i] - '0');
    }
    *out = v;
    return true;
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool word(const char *s, size_t n, const char *w)
{
    if (strlen(w) != n)
        return false;
    for (size_t i = 0; i < n; i++)
        if (lower(s[i]) != w[i])
            return false;
    return true;
}

/* guest_clock.parse_setting(): on (also real, host), off, YYYY-MM-DD at
 * 12:00, YYYY-MM-DD[T ]HH:MM. Two-digit fields, a real date. */
bool hv_j613_clock_parse(const char *s, size_t n, struct hv_j613_clock_setting *out)
{
    uint32_t y, mo, d, hh = 12, mm = 0;

    if (!s || !out)
        return false;
    if (word(s, n, "on") || word(s, n, "real") || word(s, n, "host")) {
        *out = (struct hv_j613_clock_setting){.mode = HV_J613_CLOCK_ON};
        return true;
    }
    if (word(s, n, "off")) {
        *out = (struct hv_j613_clock_setting){.mode = HV_J613_CLOCK_OFF};
        return true;
    }
    if ((n != 10 && n != 16) || s[4] != '-' || s[7] != '-' || !digits(s, 4, &y) ||
        !digits(s + 5, 2, &mo) || !digits(s + 8, 2, &d))
        return false;
    if (n == 16 && ((s[10] != 'T' && s[10] != 't' && s[10] != ' ') || s[13] != ':' ||
                    !digits(s + 11, 2, &hh) || !digits(s + 14, 2, &mm)))
        return false;
    if (!y || mo < 1 || mo > 12 || d < 1 || d > days_in_month(y, mo) || hh > 23 || mm > 59)
        return false;
    *out = (struct hv_j613_clock_setting){
        .mode = HV_J613_CLOCK_FIXED,
        .fixed_local = hv_j613_days_from_civil(y, mo, d) * SECONDS_PER_DAY + (int64_t)hh * 3600 +
                       (int64_t)mm * 60,
    };
    return true;
}

struct cursor {
    const char *s;
    size_t n, i;
};

static bool at(const struct cursor *c, char ch)
{
    return c->i < c->n && c->s[c->i] == ch;
}

static bool number(struct cursor *c, uint32_t max_digits, uint32_t max, uint32_t *out)
{
    size_t start = c->i;

    while (c->i < c->n && c->i - start < max_digits && c->s[c->i] >= '0' && c->s[c->i] <= '9')
        c->i++;
    return digits(c->s + start, c->i - start, out) && *out <= max;
}

/* POSIX "std"/"dst": 3+ letters, or <...> of letters, digits, + and -. */
static bool zone_name(struct cursor *c)
{
    size_t start;

    if (at(c, '<')) {
        start = ++c->i;
        while (c->i < c->n && c->s[c->i] != '>') {
            char ch = c->s[c->i];

            if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                  (ch >= '0' && ch <= '9') || ch == '+' || ch == '-'))
                return false;
            c->i++;
        }
        if (!at(c, '>') || c->i - start < 3)
            return false;
        c->i++;
        return true;
    }
    start = c->i;
    while (c->i < c->n &&
           ((c->s[c->i] >= 'A' && c->s[c->i] <= 'Z') || (c->s[c->i] >= 'a' && c->s[c->i] <= 'z')))
        c->i++;
    return c->i - start >= 3;
}

/* [+-]hh[:mm[:ss]] in seconds; hours up to max_hours. */
static bool hms(struct cursor *c, uint32_t max_hours, int32_t *out)
{
    uint32_t h, m = 0, sec = 0;
    bool negative = false;

    if (at(c, '+') || at(c, '-'))
        negative = c->s[c->i++] == '-';
    if (!number(c, 3, max_hours, &h))
        return false;
    if (at(c, ':')) {
        c->i++;
        if (!number(c, 2, 59, &m))
            return false;
        if (at(c, ':')) {
            c->i++;
            if (!number(c, 2, 59, &sec))
                return false;
        }
    }
    *out = (int32_t)(h * 3600 + m * 60 + sec);
    if (negative)
        *out = -*out;
    return true;
}

static bool rule(struct cursor *c, struct hv_j613_tz_rule *r)
{
    uint32_t m, w, d;

    if (!at(c, 'M'))
        return false; /* Jn and n day forms are not supported */
    c->i++;
    if (!number(c, 2, 12, &m) || !m || !at(c, '.'))
        return false;
    c->i++;
    if (!number(c, 1, 5, &w) || !w || !at(c, '.'))
        return false;
    c->i++;
    if (!number(c, 1, 6, &d))
        return false;
    r->month = (uint8_t)m;
    r->week = (uint8_t)w;
    r->wday = (uint8_t)d;
    r->time = 2 * 3600; /* POSIX default 02:00:00 */
    if (at(c, '/')) {
        c->i++;
        return hms(c, 167, &r->time); /* RFC 8536 3.3.1 allows -167..167 hours */
    }
    return true;
}

bool hv_j613_tz_parse(const char *s, size_t n, struct hv_j613_tz *out)
{
    struct cursor c = {s, n, 0};
    struct hv_j613_tz tz = {.set = true};
    int32_t posix;

    if (!s || !out || !zone_name(&c) || !hms(&c, 24, &posix) || posix < -24 * 3600 ||
        posix > 24 * 3600)
        return false;
    tz.std_offset = -posix; /* POSIX offsets count west of UTC */
    if (c.i == c.n) {
        *out = tz;
        return true;
    }
    if (!zone_name(&c))
        return false;
    tz.has_dst = true;
    tz.dst_offset = tz.std_offset + 3600;
    if (!at(&c, ',')) {
        if (!hms(&c, 24, &posix))
            return false;
        tz.dst_offset = -posix;
    }
    /* No implied rules: a DST zone must say when it switches. */
    if (!at(&c, ','))
        return false;
    c.i++;
    if (!rule(&c, &tz.start) || !at(&c, ','))
        return false;
    c.i++;
    if (!rule(&c, &tz.end) || c.i != c.n)
        return false;
    *out = tz;
    return true;
}

bool hv_j613_tz_parse_minutes(const char *s, size_t n, struct hv_j613_tz *out)
{
    bool negative = false;
    uint32_t v;

    if (!s || !out || !n)
        return false;
    if (s[0] == '+' || s[0] == '-') {
        negative = s[0] == '-';
        s++;
        n--;
    }
    if (n > 4 || !digits(s, n, &v))
        return false;
    int32_t minutes = negative ? -(int32_t)v : (int32_t)v;
    if (minutes < HV_J613_UTC_OFFSET_MIN_MINUTES || minutes > HV_J613_UTC_OFFSET_MAX_MINUTES)
        return false;
    *out = (struct hv_j613_tz){.set = true, .std_offset = minutes * 60};
    return true;
}

/* ---- zone arithmetic ---- */

/* Local seconds (as if UTC) at which rule fires in year. */
static int64_t rule_local(int64_t year, const struct hv_j613_tz_rule *r)
{
    int64_t first = hv_j613_days_from_civil(year, r->month, 1);
    /* 1970-01-01 was a Thursday (wday 4). */
    int64_t first_wday = (first + 4) - 7 * floor_div(first + 4, 7);
    int64_t day = 1 + ((int64_t)r->wday - first_wday + 7) % 7 + 7 * ((int64_t)r->week - 1);

    while (day > days_in_month(year, r->month))
        day -= 7;
    return (first + day - 1) * SECONDS_PER_DAY + r->time;
}

int32_t hv_j613_tz_offset_at(const struct hv_j613_tz *tz, int64_t utc)
{
    int64_t year, start, end;
    unsigned month, day;
    bool dst;

    if (!tz || !tz->set)
        return 0;
    if (!tz->has_dst)
        return tz->std_offset;
    hv_j613_civil_from_days(floor_div(utc + tz->std_offset, SECONDS_PER_DAY), &year, &month, &day);
    start = rule_local(year, &tz->start) - tz->std_offset;
    end = rule_local(year, &tz->end) - tz->dst_offset;
    if (start < end)
        dst = utc >= start && utc < end; /* northern hemisphere */
    else
        dst = !(utc >= end && utc < start); /* southern: DST over the new year */
    return dst ? tz->dst_offset : tz->std_offset;
}

/* ---- RTC ---- */

void hv_j613_rtc_decode(const uint8_t clkm[HV_J613_RTC_BYTES],
                        const uint8_t offset[HV_J613_RTC_BYTES], int64_t *utc, uint32_t *frac)
{
    const uint64_t mask = (1ULL << (8 * HV_J613_RTC_BYTES)) - 1;
    const uint64_t sign = 1ULL << (8 * HV_J613_RTC_BYTES - 1);
    uint64_t ctr = 0, off = 0, sum;
    int64_t ticks;

    for (unsigned i = 0; i < HV_J613_RTC_BYTES; i++) {
        ctr |= (uint64_t)clkm[i] << (8 * i);
        off |= (uint64_t)offset[i] << (8 * i);
    }
    /* sign_extend64(ctr + off, RTC_BITS - 1) */
    sum = (ctr + off) & mask;
    if (sum & sign)
        sum |= ~mask;
    ticks = (int64_t)sum;
    /* ">> RTC_SEC_SHIFT" (arithmetic, i.e. floor), without shifting a negative */
    *frac = (uint32_t)(sum & ((1u << HV_J613_RTC_SEC_SHIFT) - 1));
    *utc = (ticks - (int64_t)*frac) / (1LL << HV_J613_RTC_SEC_SHIFT);
}

static bool in_mu_window(int64_t seconds)
{
    return seconds >= HV_J613_WALL_MIN && seconds < HV_J613_WALL_MAX;
}

enum hv_j613_clock_status hv_j613_clock_compute(const struct hv_j613_clock_setting *setting,
                                                const struct hv_j613_tz *tz,
                                                const struct hv_j613_rtc_sample *rtc,
                                                uint64_t cntpct, uint64_t cntfrq,
                                                struct hv_j613_wall_clock *out)
{
    int64_t local;

    memset(out, 0, sizeof(*out));
    switch (setting ? setting->mode : HV_J613_CLOCK_ON) {
        case HV_J613_CLOCK_OFF:
            return HV_J613_CLOCK_STATUS_OFF;
        case HV_J613_CLOCK_FIXED:
            /* guest_clock.wall_seconds(): outside Mu's window = same as off */
            if (!in_mu_window(setting->fixed_local))
                return HV_J613_CLOCK_OUT_OF_RANGE;
            out->seconds = (uint64_t)setting->fixed_local;
            out->counter = cntpct;
            return HV_J613_CLOCK_SET;
        case HV_J613_CLOCK_ON:
            break;
    }
    if (!rtc)
        return HV_J613_CLOCK_RTC_FAILED;
    if (!in_mu_window(rtc->utc) || rtc->frac >= (1u << HV_J613_RTC_SEC_SHIFT))
        return HV_J613_CLOCK_RTC_IMPLAUSIBLE;
    out->utc_offset = hv_j613_tz_offset_at(tz, rtc->utc);
    local = rtc->utc + out->utc_offset;
    if (!in_mu_window(local))
        return HV_J613_CLOCK_OUT_OF_RANGE;
    out->seconds = (uint64_t)local;
    /* Pair the whole second with the counter at its start, not at the read. */
    out->counter = rtc->cntpct;
    if (cntfrq) {
        uint64_t back = ((uint64_t)rtc->frac * cntfrq) >> HV_J613_RTC_SEC_SHIFT;

        if (back <= rtc->cntpct)
            out->counter = rtc->cntpct - back;
    }
    return HV_J613_CLOCK_SET;
}

const char *hv_j613_clock_status_name(enum hv_j613_clock_status status)
{
    switch (status) {
        case HV_J613_CLOCK_SET:
            return "set";
        case HV_J613_CLOCK_STATUS_OFF:
            return "clock=off";
        case HV_J613_CLOCK_RTC_FAILED:
            return "RTC read failed";
        case HV_J613_CLOCK_RTC_IMPLAUSIBLE:
            return "RTC implausible (before 2020 or from 2100)";
        case HV_J613_CLOCK_OUT_OF_RANGE:
            return "time outside Mu's 2020..2099 window";
    }
    return "unknown";
}

bool hv_j613_adt_set_wall_clock(struct hv_adt_edit *ed, const struct hv_j613_wall_clock *clock)
{
    uint8_t value[16];
    uint32_t chosen;

    if (!ed || !clock)
        return false;
    for (unsigned i = 0; i < 8; i++) {
        value[i] = (uint8_t)(clock->seconds >> (8 * i));
        value[8 + i] = (uint8_t)(clock->counter >> (8 * i));
    }
    chosen = hv_adt_edit_find(ed, "/chosen", NULL);
    return chosen != HV_ADT_EDIT_NONE &&
           hv_adt_edit_setprop(ed, chosen, "wom-wall-clock", value, sizeof(value));
}
