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
        /* the assisted switches below are all off unless the file says otherwise */
        .cpu = HV_J613_CPU_OFF,
        .m3 = 0,
        .usbio = 0,
        .usbio_bt = false,
        .usb_hotplug = HV_J613_USB_HOTPLUG_OFF,
        .lid = HV_J613_LID_OFF,
        .sensors = false,
        .pmp = HV_J613_PMP_OFF,
        .display_notch = false,
        .display_probe = false,
        .gpu_probe = false,
        .poweroff = false,
    };
}

const char *const hv_j613_m3_names[HV_J613_M3_COUNT] = {
    "p-chickens", "e-chickens", "dc-mva", "siq", "cntrdir", "wfi-ret", "nex-pg", "acc-bp",
};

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

struct word {
    const char *word;
    uint32_t value;
};

/* One word of a table (tools/j613/<switch>.py _WORDS without the empty string). */
static bool parse_word(const char *s, size_t n, const struct word *table, size_t count,
                       uint32_t *out)
{
    for (size_t i = 0; i < count; i++) {
        if (equals(s, n, table[i].word)) {
            *out = table[i].value;
            return true;
        }
    }
    return false;
}

#define PARSE_WORD(v, vn, table, out) parse_word(v, vn, table, sizeof(table) / sizeof(table[0]), out)

static bool is_list_sep(char c)
{
    return c == ',' || c == ' ' || c == '\t';
}

/* Next word of a comma/space separated list; false at the end. */
static bool next_word(const char *s, size_t n, size_t *pos, size_t *ws, size_t *wn)
{
    while (*pos < n && is_list_sep(s[*pos]))
        (*pos)++;
    if (*pos == n)
        return false;
    *ws = *pos;
    while (*pos < n && !is_list_sep(s[*pos]))
        (*pos)++;
    *wn = *pos - *ws;
    return true;
}

/* tools/j613/m3tune.py parse(): names (and "off"/"0", skipped) -> mask. */
static bool parse_m3(const char *s, size_t n, uint32_t *out)
{
    size_t pos = 0, ws, wn;
    uint32_t mask = 0;

    if (!n)
        return false;
    while (next_word(s, n, &pos, &ws, &wn)) {
        bool known = false;

        if (equals(s + ws, wn, "off") || equals(s + ws, wn, "0"))
            continue;
        for (uint32_t i = 0; i < HV_J613_M3_COUNT; i++) {
            if (equals(s + ws, wn, hv_j613_m3_names[i])) {
                mask |= 1u << i;
                known = true;
            }
        }
        if (!known)
            return false;
    }
    *out = mask;
    return true;
}

/* tools/j613/usbio.py parse(): "off"/"0" alone, or diag/gblhost/gbl-host/bt words. */
static bool parse_usbio(const char *s, size_t n, uint32_t *bits, bool *bt)
{
    size_t pos = 0, ws, wn, words = 0;
    uint32_t b = 0;
    bool off = false, t = false;

    while (next_word(s, n, &pos, &ws, &wn)) {
        words++;
        if (equals(s + ws, wn, "off") || equals(s + ws, wn, "0"))
            off = true;
        else if (equals(s + ws, wn, "diag"))
            b |= HV_J613_USBIO_DIAG;
        else if (equals(s + ws, wn, "gblhost") || equals(s + ws, wn, "gbl-host"))
            b |= HV_J613_USBIO_GBL_HOST;
        else if (equals(s + ws, wn, "bt"))
            t = true;
        else
            return false;
    }
    if (!words || (off && words != 1))
        return false;
    *bits = b;
    *bt = t;
    return true;
}

static const struct word cpu_words[] = {
    {"off", HV_J613_CPU_OFF},     {"0", HV_J613_CPU_OFF},  {"fixed", HV_J613_CPU_FIXED},
    {"1", HV_J613_CPU_FIXED},     {"auto", HV_J613_CPU_AUTO}, {"2", HV_J613_CPU_AUTO},
};
static const struct word lid_words[] = {
    {"off", HV_J613_LID_OFF}, {"0", HV_J613_LID_OFF},   {"on", HV_J613_LID_ON},
    {"1", HV_J613_LID_ON},    {"events", HV_J613_LID_ON}, {"poll", HV_J613_LID_POLL},
    {"2", HV_J613_LID_POLL},
};
static const struct word pmp_words[] = {
    {"off", HV_J613_PMP_OFF},     {"0", HV_J613_PMP_OFF},     {"probe", HV_J613_PMP_PROBE},
    {"1", HV_J613_PMP_PROBE},     {"start", HV_J613_PMP_START}, {"2", HV_J613_PMP_START},
    {"on", HV_J613_PMP_ON},       {"floor", HV_J613_PMP_ON},  {"3", HV_J613_PMP_ON},
};
static const struct word usb_hotplug_words[] = {
    {"off", HV_J613_USB_HOTPLUG_OFF},    {"0", HV_J613_USB_HOTPLUG_OFF},
    {"on", HV_J613_USB_HOTPLUG_ON},      {"1", HV_J613_USB_HOTPLUG_ON},
    {"hotplug", HV_J613_USB_HOTPLUG_ON}, {"watch", HV_J613_USB_HOTPLUG_WATCH},
    {"2", HV_J613_USB_HOTPLUG_WATCH},
};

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
    if (equals(k, kn, "cpu"))
        return PARSE_WORD(v, vn, cpu_words, &c->cpu);
    if (equals(k, kn, "m3"))
        return parse_m3(v, vn, &c->m3);
    if (equals(k, kn, "usbio"))
        return parse_usbio(v, vn, &c->usbio, &c->usbio_bt);
    if (equals(k, kn, "usb_hotplug"))
        return PARSE_WORD(v, vn, usb_hotplug_words, &c->usb_hotplug);
    if (equals(k, kn, "lid"))
        return PARSE_WORD(v, vn, lid_words, &c->lid);
    if (equals(k, kn, "sensors"))
        return parse_bool(v, vn, &c->sensors);
    if (equals(k, kn, "pmp"))
        return PARSE_WORD(v, vn, pmp_words, &c->pmp);
    if (equals(k, kn, "display_notch"))
        return parse_bool(v, vn, &c->display_notch);
    if (equals(k, kn, "display_probe"))
        return parse_bool(v, vn, &c->display_probe);
    if (equals(k, kn, "gpu_probe"))
        return parse_bool(v, vn, &c->gpu_probe);
    if (equals(k, kn, "poweroff"))
        return parse_bool(v, vn, &c->poweroff);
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
