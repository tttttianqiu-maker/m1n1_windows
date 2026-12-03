/* SPDX-License-Identifier: MIT */

/* See wlan_files.h. No allocation, no printing: m1n1 (hv_j613_wifi.c) and host tests. */

#include "wlan_files.h"

#include <string.h>

#include "hv_cpio.h"
#include "sha256.h"

const char *const wlan_fw_kind_ext[WLAN_FW_KINDS] = {
    [WLAN_FW_BIN] = "bin",
    [WLAN_FW_TXT] = "txt",
    [WLAN_FW_CLM] = "clm_blob",
    [WLAN_FW_TXCAP] = "txcap_blob",
    [WLAN_FW_SIG] = "sig",
};

/* Bounded string building; false (and dst untouched past cap) when it does not fit. */
static bool put(char *dst, size_t cap, size_t *len, const char *s)
{
    size_t n = strlen(s);

    if (*len + n + 1 > cap)
        return false;
    memcpy(dst + *len, s, n + 1);
    *len += n;
    return true;
}

static void hex_lower(uint32_t value, char *out)
{
    static const char digits[] = "0123456789abcdef";
    char tmp[8];
    int n = 0;

    do {
        tmp[n++] = digits[value & 0xf];
        value >>= 4;
    } while (value);
    for (int i = 0; i < n; i++)
        out[i] = tmp[n - 1 - i];
    out[n] = '\0';
}

static void dec(uint32_t value, char *out)
{
    char tmp[10];
    int n = 0;

    do {
        tmp[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    for (int i = 0; i < n; i++)
        out[i] = tmp[n - 1 - i];
    out[n] = '\0';
}

/* ---- names (wifi_fw.py LINUX_FWNAMES, FIRST_C, stepping_base, linux_fw_base) ---- */

static const struct {
    uint16_t chip;
    uint32_t revmask;
    const char *name;
} linux_fwnames[] = {
    {0x4377, 0xFFFFFFFF, "4377b3"}, {0x4378, 0x0000000F, "4378b1"},
    {0x4378, 0xFFFFFFE0, "4378b3"}, {0x4387, 0xFFFFFFFF, "4387c2"},
    {0x4388, 0x0000000F, "4388b0"}, {0x4388, 0xFFFFFFF0, "4388c0"},
};

static int first_c(uint16_t chip)
{
    if (chip == 0x4388)
        return 4;
    if (chip == 0x4387)
        return 5;
    return -1;
}

size_t wlan_fw_bases(uint16_t chip, uint8_t chiprev, char out[WLAN_FW_MAX_BASES][WLAN_FW_BASE_LEN])
{
    size_t n = 0;
    int first = first_c(chip);

    if (first >= 0 && chiprev >= first) {
        char step[12];
        hex_lower(chip, out[n]);
        dec((uint32_t)(chiprev - first), step);
        size_t len = strlen(out[n]);
        out[n][len++] = 'c';
        out[n][len] = '\0';
        if (put(out[n], WLAN_FW_BASE_LEN, &len, step))
            n++;
    }
    for (size_t i = 0; i < sizeof(linux_fwnames) / sizeof(linux_fwnames[0]); i++) {
        if (linux_fwnames[i].chip != chip || chiprev >= 32 ||
            !(linux_fwnames[i].revmask & (1u << chiprev)))
            continue;
        if (!(n && strcmp(out[0], linux_fwnames[i].name) == 0)) {
            size_t len = 0;
            out[n][0] = '\0';
            put(out[n], WLAN_FW_BASE_LEN, &len, linux_fwnames[i].name);
            n++;
        }
        break; /* linux_fw_base(): the first matching row */
    }
    return n;
}

size_t wlan_fw_board_types(const struct wlan_fw_ident *id,
                           char out[WLAN_FW_MAX_BOARDS][WLAN_FW_BOARD_LEN])
{
    const char *parts[WLAN_FW_MAX_BOARDS][6];
    size_t n;

    if (id->board && id->board[0] && id->antenna[0] && id->otp_valid) {
        const char *b = id->board, *m = id->module, *v = id->vendor, *r = id->version,
                   *a = id->antenna;
        const char *rows[WLAN_FW_MAX_BOARDS][6] = {
            {b, m, v, r, a, NULL}, {b, m, v, r, NULL}, {b, m, v, NULL},
            {b, m, NULL},          {b, a, NULL},       {b, NULL},
        };
        memcpy(parts, rows, sizeof(rows));
        n = WLAN_FW_MAX_BOARDS;
    } else {
        parts[0][0] = id->board ? id->board : "";
        parts[0][1] = NULL;
        n = 1;
    }
    for (size_t i = 0; i < n; i++) {
        size_t len = 0;
        out[i][0] = '\0';
        for (size_t j = 0; j < 6 && parts[i][j]; j++)
            if ((j && !put(out[i], WLAN_FW_BOARD_LEN, &len, "-")) ||
                !put(out[i], WLAN_FW_BOARD_LEN, &len, parts[i][j]))
                out[i][0] = '\0'; /* too long: never matches a file */
    }
    return n;
}

/* ---- selection (wifi_fw.select) ---- */

static bool make_name(char *name, const char *base, const char *board, const char *ext)
{
    size_t len = 0;

    name[0] = '\0';
    return board[0] && put(name, WLAN_FW_NAME_LEN, &len, "brcmfmac") &&
           put(name, WLAN_FW_NAME_LEN, &len, base) &&
           put(name, WLAN_FW_NAME_LEN, &len, "-pcie.") &&
           put(name, WLAN_FW_NAME_LEN, &len, board) && put(name, WLAN_FW_NAME_LEN, &len, ".") &&
           put(name, WLAN_FW_NAME_LEN, &len, ext);
}

static void select_base(const void *cpio, size_t size, const char *base,
                        char boards[WLAN_FW_MAX_BOARDS][WLAN_FW_BOARD_LEN], size_t nboards,
                        struct wlan_fw_choice *c)
{
    memset(c, 0, sizeof(*c));
    memcpy(c->base, base, WLAN_FW_BASE_LEN);
    for (int kind = 0; kind < WLAN_FW_KINDS; kind++) {
        for (size_t b = 0; b < nboards; b++) {
            char name[WLAN_FW_NAME_LEN];
            if (!make_name(name, base, boards[b], wlan_fw_kind_ext[kind]))
                continue;
            if (hv_cpio_find_file(cpio, size, name, &c->data[kind], &c->size[kind])) {
                memcpy(c->name[kind], name, WLAN_FW_NAME_LEN);
                break;
            }
            c->data[kind] = NULL;
            c->size[kind] = 0;
        }
    }
}

bool wlan_fw_select(const void *cpio, size_t size, const struct wlan_fw_ident *id,
                    struct wlan_fw_choice *out)
{
    char bases[WLAN_FW_MAX_BASES][WLAN_FW_BASE_LEN];
    char boards[WLAN_FW_MAX_BOARDS][WLAN_FW_BOARD_LEN];
    struct wlan_fw_choice found[WLAN_FW_MAX_BASES];
    size_t nbases = wlan_fw_bases(id->chip, id->chiprev, bases);
    size_t nboards = wlan_fw_board_types(id, boards);

    memset(out, 0, sizeof(*out));
    if (!cpio)
        return false;
    for (size_t i = 0; i < nbases; i++) {
        select_base(cpio, size, bases[i], boards, nboards, &found[i]);
        if (found[i].data[WLAN_FW_BIN] && found[i].data[WLAN_FW_TXT]) {
            *out = found[i];
            return true;
        }
    }
    for (size_t i = 0; i < nbases; i++) {
        if (found[i].data[WLAN_FW_BIN]) {
            *out = found[i];
            out->without_nvram = true;
            return true;
        }
    }
    return false;
}

void wlan_fw_antenna_from_sku(const void *raw, size_t len, char out[9])
{
    const uint8_t *p = raw;
    size_t n = 0;

    out[0] = '\0';
    if (!raw || len < 16)
        return;
    while (n < 8 && p[8 + n]) {
        out[n] = (char)p[8 + n];
        n++;
    }
    out[n] = '\0';
}

/* ---- NVRAM (wifi_fw.nvram_blob = brcmfmac firmware.c brcmf_fw_nvram_strip) ---- */

static bool nvram_char(char c)
{
    unsigned char u = (unsigned char)c;
    return c != '#' && u >= 0x20 && u < 0x7f;
}

static bool starts(const char *s, size_t n, const char *prefix)
{
    size_t p = strlen(prefix);
    return n >= p && memcmp(s, prefix, p) == 0;
}

static size_t next_line(const char *t, size_t n, size_t i)
{
    while (i < n && t[i] != '\n')
        i++;
    return i < n ? i + 1 : n;
}

static bool emit(uint8_t *out, size_t cap, size_t *o, const char *s, size_t n)
{
    if (*o + n + 1 > cap)
        return false;
    memcpy(out + *o, s, n);
    out[*o + n] = 0;
    *o += n + 1;
    return true;
}

int wlan_nvram_blob(const char *t, size_t n, const uint8_t *mac, uint8_t *out, size_t cap,
                    size_t *out_len)
{
    size_t i = 0, o = 0, size = 0, entries = 0;
    bool boardrev = false;

    *out_len = 0;
    if (!t)
        return -1;
    while (i < n) {
        char c = t[i];
        if (c == '#' || c == '\n') {
            i = next_line(t, n, i);
            continue;
        }
        if (!nvram_char(c) || c == ' ') {
            i++;
            continue;
        }
        size_t start = i;
        while (i < n && t[i] != '=' && nvram_char(t[i]) && t[i] != ' ')
            i++;
        if (i >= n || t[i] != '=') { /* "'=' expected, skip invalid key entry" */
            i = next_line(t, n, i);
            continue;
        }
        const char *key = t + start;
        size_t key_len = i - start;
        if (starts(key, key_len, "devpath") || starts(key, key_len, "pcie/"))
            return -2;
        bool skip = starts(key, key_len, "RAW1") || (mac && starts(key, key_len, "macaddr"));
        boardrev |= starts(key, key_len, "boardrev");
        i++;
        while (i < n && nvram_char(t[i]))
            i++;
        if (skip)
            continue;
        size_t len = i - start;
        if (size + len + 1 >= WLAN_NVRAM_MAX)
            break;
        if (!emit(out, cap, &o, t + start, len))
            return -3;
        size += len + 1;
        entries++;
    }
    if (!entries)
        return -1;
    if (!boardrev && !emit(out, cap, &o, "boardrev=0xff", 13))
        return -3;
    if (mac) {
        static const char digits[] = "0123456789abcdef";
        char m[8 + 17] = "macaddr=";
        for (int k = 0; k < 6; k++) {
            m[8 + 3 * k] = digits[mac[k] >> 4];
            m[9 + 3 * k] = digits[mac[k] & 0xf];
            if (k < 5)
                m[10 + 3 * k] = ':';
        }
        if (!emit(out, cap, &o, m, sizeof(m)))
            return -3;
    }
    size_t padded = (o + 1 + 3) / 4 * 4;
    if (padded + 4 > cap)
        return -3;
    memset(out + o, 0, padded - o);
    uint32_t words = (uint32_t)(padded / 4);
    uint32_t token = ((~words & 0xffffu) << 16) | (words & 0xffffu);
    for (int k = 0; k < 4; k++)
        out[padded + k] = (uint8_t)(token >> (8 * k));
    *out_len = padded + 4;
    return 0;
}

/* ---- random seed ---- */

static void put_le(struct sha256_ctx *ctx, uint64_t value, int bytes)
{
    uint8_t b[8];
    for (int i = 0; i < bytes; i++)
        b[i] = (uint8_t)(value >> (8 * i));
    sha256_update(ctx, b, (size_t)bytes);
}

void wlan_seed_derive(const void *sep, size_t sep_len, const void *adt, size_t adt_len,
                      uint64_t salt, uint8_t out[WLAN_SEED_SIZE])
{
    static const char tag[] = "j613-wifi-seed";
    struct sha256_ctx ctx;

    for (uint32_t i = 0; i < WLAN_SEED_SIZE / SHA256_SIZE; i++) {
        sha256_init(&ctx);
        sha256_update(&ctx, tag, sizeof(tag) - 1);
        put_le(&ctx, i, 4);
        put_le(&ctx, sep_len, 4);
        if (sep_len)
            sha256_update(&ctx, sep, sep_len);
        put_le(&ctx, adt_len, 4);
        if (adt_len)
            sha256_update(&ctx, adt, adt_len);
        put_le(&ctx, salt, 8);
        sha256_final(&ctx, out + SHA256_SIZE * i);
    }
}

/* ---- saved networks (wlan.h struct wlan_nets / wlan_net, wlan.c net_ok) ---- */

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int wlan_nets_file_check(const void *buf, size_t size)
{
    const uint8_t *p = buf;
    uint32_t count;
    int usable = 0;

    if (!buf || size != WLAN_NETS_FILE_SIZE)
        return -1;
    if (le32(p) != 0x53544e57) /* "WNTS" */
        return -2;
    count = le32(p + 4);
    if (count > 8)
        return -3;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *net = p + 8 + 140 * i;
        uint32_t ssid_len = le32(net + 4), pass_len = le32(net + 72);
        if (le32(net) == 0x54454e57 /* "WNET" */ && ssid_len >= 1 && ssid_len <= 32 &&
            pass_len <= 63)
            usable++;
    }
    return usable;
}
