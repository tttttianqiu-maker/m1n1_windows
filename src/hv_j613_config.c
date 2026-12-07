/* SPDX-License-Identifier: MIT */

#include "hv_j613_config.h"

#include <string.h>

void hv_j613_config_defaults(struct hv_j613_config *config)
{
    *config = (struct hv_j613_config){
        .standalone = false,
        .mtp = true,
        .trackpad = true,
        .screen = true,
        .screen_rows = 0,
        .battery = false,
        .kbdlight = HV_J613_KBDLIGHT_OFF,
        .usb_reset = false,
        .usb_tunables = false,
        .wifi = HV_J613_WIFI_OFF,
        .log_esp = true,
    };
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static bool equals(const char *s, size_t n, const char *word)
{
    return strlen(word) == n && memcmp(s, word, n) == 0;
}

static bool parse_bool(const char *s, size_t n, bool *out)
{
    if (equals(s, n, "on") || equals(s, n, "1") || equals(s, n, "yes") || equals(s, n, "true")) {
        *out = true;
        return true;
    }
    if (equals(s, n, "off") || equals(s, n, "0") || equals(s, n, "no") ||
        equals(s, n, "false")) {
        *out = false;
        return true;
    }
    return false;
}

static bool parse_u32(const char *s, size_t n, uint32_t max, uint32_t *out)
{
    uint64_t value = 0;

    if (!n || n > 10)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return false;
        value = value * 10 + (uint64_t)(s[i] - '0');
    }
    if (value > max)
        return false;
    *out = (uint32_t)value;
    return true;
}

static bool apply(struct hv_j613_config *c, const char *k, size_t kn, const char *v, size_t vn)
{
    if (equals(k, kn, "standalone"))
        return parse_bool(v, vn, &c->standalone);
    if (equals(k, kn, "mtp"))
        return parse_bool(v, vn, &c->mtp);
    if (equals(k, kn, "trackpad"))
        return parse_bool(v, vn, &c->trackpad);
    if (equals(k, kn, "screen"))
        return parse_bool(v, vn, &c->screen);
    if (equals(k, kn, "screen_rows"))
        return parse_u32(v, vn, 4096, &c->screen_rows);
    if (equals(k, kn, "battery"))
        return parse_bool(v, vn, &c->battery);
    if (equals(k, kn, "usb_reset"))
        return parse_bool(v, vn, &c->usb_reset);
    if (equals(k, kn, "usb_tunables"))
        return parse_bool(v, vn, &c->usb_tunables);
    if (equals(k, kn, "clock"))
        return hv_j613_clock_parse(v, vn, &c->clock);
    /* One zone source only: a second tz= / utc_offset_minutes= is an error. */
    if (equals(k, kn, "tz"))
        return !c->tz.set && hv_j613_tz_parse(v, vn, &c->tz);
    if (equals(k, kn, "utc_offset_minutes"))
        return !c->tz.set && hv_j613_tz_parse_minutes(v, vn, &c->tz);
    if (equals(k, kn, "wifi")) {
        static const char *const modes[] = {
            [HV_J613_WIFI_OFF] = "off",
            [HV_J613_WIFI_PROBE] = "probe",
            [HV_J613_WIFI_BOOT] = "boot",
            [HV_J613_WIFI_ON] = "on",
        };
        for (uint32_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
            if (equals(v, vn, modes[i])) {
                c->wifi = i;
                return true;
            }
        }
        return false;
    }
    if (equals(k, kn, "log")) {
        /* Only the two words the docs name: a typo must not silently pick one. */
        if (equals(v, vn, "esp")) {
            c->log_esp = true;
            return true;
        }
        if (equals(v, vn, "off")) {
            c->log_esp = false;
            return true;
        }
        return false;
    }
    if (equals(k, kn, "kbdlight")) {
        if (equals(v, vn, "off")) {
            c->kbdlight = HV_J613_KBDLIGHT_OFF;
            return true;
        }
        if (equals(v, vn, "on")) {
            c->kbdlight = 3; /* run_uefi.py default level */
            return true;
        }
        return parse_u32(v, vn, 8, &c->kbdlight);
    }
    c->unknown_keys++;
    return true;
}

bool hv_j613_config_parse(const char *text, size_t length, struct hv_j613_config *config)
{
    struct hv_j613_config parsed;
    uint32_t line = 0;
    size_t pos = 0;

    hv_j613_config_defaults(config);
    if (!text || length > HV_J613_CONFIG_MAX_SIZE)
        return false;
    hv_j613_config_defaults(&parsed);

    while (pos < length) {
        size_t start = pos, end, eq, ks, ke, vs, ve;

        line++;
        while (pos < length && text[pos] != '\n')
            pos++;
        end = pos;
        if (pos < length)
            pos++; /* skip '\n' */

        for (size_t i = start; i < end; i++) {
            if (text[i] == '#' || text[i] == '\0') {
                end = i;
                break;
            }
        }
        ks = start;
        while (ks < end && is_space(text[ks]))
            ks++;
        if (ks == end)
            continue; /* blank or comment */

        for (eq = ks; eq < end && text[eq] != '='; eq++)
            ;
        if (eq == end) {
            config->error_line = line;
            return false;
        }
        ke = eq;
        while (ke > ks && is_space(text[ke - 1]))
            ke--;
        vs = eq + 1;
        while (vs < end && is_space(text[vs]))
            vs++;
        ve = end;
        while (ve > vs && is_space(text[ve - 1]))
            ve--;
        if (ke == ks || !apply(&parsed, text + ks, ke - ks, text + vs, ve - vs)) {
            config->error_line = line;
            return false;
        }
    }
    *config = parsed;
    return true;
}
