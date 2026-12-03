/* SPDX-License-Identifier: ISC */
/*
 * Dongle control for m1n1's Broadcom FullMAC port (J613 BCM4388): iovars, the bring-up
 * commands Linux brcmfmac issues after the bus is up (common.c brcmf_c_preinit_dcmds:
 * MAC, revinfo, CLM/TxCap/calibration blob download, version, mpc, scan times; fweh.c
 * event mask; feature.c capabilities and join interface version), escan
 * (brcmf_run_escan, brcmf_cfg80211_escan_handler) and WPA2-PSK / WPA3-SAE joins with the
 * firmware supplicant the way cfg80211.c brcmf_cfg80211_connect does them (wpa_auth, auth,
 * wsec, mfp, sup_wpa, wpaie, WSEC_PMK or the SAE password, "join" with the versioned
 * ext-join struct, SET_SSID fallback).
 *
 * Copyright (c) 2010-2014 Broadcom Corporation (brcmfmac)
 * Copyright (c) 2023 Daniel Berlin (join_param.c, versioned join structures)
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
 * SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#include "brcm.h"
#include "brcm_msgbuf.h"
#ifndef BRCM_HOST_TEST
#include "string.h"
#include "utils.h"
#endif

#define C_UP                    2
#define C_SET_INFRA             20
#define C_GET_BSSID             23
#define C_SET_SSID              26
#define C_DISASSOC              52
#define C_GET_REVINFO           98
#define C_GET_RSSI              127
#define C_SET_SCAN_CHANNEL_TIME 185
#define C_SET_SCAN_UNASSOC_TIME 187
#define C_GET_VAR               262
#define C_SET_VAR               263
#define C_SET_WSEC_PMK          268
#define C_SET_PM                86
#define C_GET_RATE              12
#define C_SET_FAKEFRAG          219
#define C_SET_SCAN_PASSIVE_TIME 258
#define PM_FAST                 2
#define WPA2_AUTH_UNSPECIFIED   0x0040

#define TKIP_ENABLED      0x0002
#define AES_ENABLED       0x0004
#define WPA2_AUTH_PSK     0x0080
#define WPA3_AUTH_SAE_PSK 0x40000
#define AUTH_SAE          3
#define MFP_NONE          0
#define MFP_CAPABLE       1
#define WSEC_PASSPHRASE   0x0001
#define MAX_CHUNK_LEN    1400
#define DL_BEGIN         0x0002
#define DL_END           0x0004
#define DL_TYPE_CLM      2
#define DLOAD_HANDLER_VER 1
#define DLOAD_FLAG_VER_SHIFT 12

static u8 iobuf[8192];
u8 brcm_mac[6];
static u16 join_version;
static bool fw_up;

int brcm_iovar_get(const char *name, void *data, u32 len)
{
    u32 nl = strlen(name) + 1;
    if (nl + len > sizeof(iobuf))
        return -1;
    memset(iobuf, 0, nl + len);
    memcpy(iobuf, name, nl);
    if (data && len)
        memcpy(iobuf + nl, data, len);
    int ret = brcm_ioctl(C_GET_VAR, iobuf, nl + len, NULL);
    if (!ret && data)
        memcpy(data, iobuf, len);
    return ret;
}

int brcm_iovar_set(const char *name, const void *data, u32 len)
{
    u32 nl = strlen(name) + 1;
    if (nl + len > sizeof(iobuf))
        return -1;
    memcpy(iobuf, name, nl);
    if (len)
        memcpy(iobuf + nl, data, len);
    int ret = brcm_ioctl(C_SET_VAR, iobuf, nl + len, NULL);
    memset(iobuf, 0, nl + len); /* key material (SAE password) does not stay here */
    return ret;
}

int brcm_iovar_int_set(const char *name, u32 val)
{
    return brcm_iovar_set(name, &val, 4);
}

int brcm_iovar_int_get(const char *name, u32 *val)
{
    *val = 0;
    return brcm_iovar_get(name, val, 4);
}

static int cmd_int_set(u32 cmd, u32 val)
{
    return brcm_ioctl(cmd, &val, 4, NULL);
}

/* first line of a firmware string iovar, for the log */
static void log_string_iovar(const char *name)
{
    static char buf[256];
    memset(buf, 0, sizeof(buf));
    int ret = brcm_iovar_get(name, buf, sizeof(buf));
    buf[sizeof(buf) - 1] = 0;
    for (char *p = buf; *p; p++)
        if (*p == '\n' || *p == '\r') {
            *p = 0;
            break;
        }
    if (ret)
        printf("wlan: %s: error %d\n", name, ret);
    else
        printf("wlan: %s: %s\n", name, buf);
}

/* common.c brcmf_c_download_blob: "clmload"/"txcapload"/"calload" in 1400-byte chunks */
static int download_blob(const char *loadvar, const char *statvar, const u8 *data, u32 size)
{
    static u8 chunk[12 + MAX_CHUNK_LEN];
    u16 flag = DL_BEGIN;
    u32 done = 0;
    int ret = 0;

    while (done < size) {
        u32 n = size - done;
        if (n > MAX_CHUNK_LEN)
            n = MAX_CHUNK_LEN;
        else
            flag |= DL_END;
        u16 f = flag | (DLOAD_HANDLER_VER << DLOAD_FLAG_VER_SHIFT), type = DL_TYPE_CLM;
        u32 crc = 0;
        memcpy(chunk + 0, &f, 2);
        memcpy(chunk + 2, &type, 2);
        memcpy(chunk + 4, &n, 4);
        memcpy(chunk + 8, &crc, 4);
        memcpy(chunk + 12, data + done, n);
        ret = brcm_iovar_set(loadvar, chunk, 12 + n);
        if (ret)
            break;
        flag &= ~DL_BEGIN;
        done += n;
    }
    if (ret) {
        u32 status = 0;
        brcm_iovar_int_get(statvar, &status);
        printf("wlan: %s (%u bytes) failed at %u: error %d, %s %u\n", loadvar, size, done, ret,
               statvar, status);
        return ret;
    }
    printf("wlan: %s: %u bytes loaded\n", loadvar, size);
    return 0;
}

static void enable_events(void)
{
    /* the events the join and link tracking need; fweh.c always adds IF */
    static const u8 wanted[] = {BRCM_E_SET_SSID,     BRCM_E_JOIN,       BRCM_E_AUTH,
                                BRCM_E_DEAUTH,       BRCM_E_DEAUTH_IND, BRCM_E_ASSOC,
                                BRCM_E_REASSOC,      BRCM_E_DISASSOC,   BRCM_E_DISASSOC_IND,
                                BRCM_E_LINK,         BRCM_E_ROAM,       BRCM_E_PSK_SUP,
                                BRCM_E_IF,           BRCM_E_ESCAN_RESULT};
    /*
     * fweh.c brcmf_fweh_init_events + brcmf_fweh_activate_events: read the firmware's mask
     * length with event_msgs_ext (version 1), then set a mask built from zero, so the
     * firmware's default events do not flood the log. Fallback: plain event_msgs.
     */
    u8 ext[4 + 32];
    memset(ext, 0, sizeof(ext));
    ext[0] = 1;  /* EVENTMSGS_VER */
    ext[1] = 0;  /* EVENTMSGS_NONE */
    ext[2] = 32; /* len */
    ext[3] = 32; /* maxgetsize */
    if (!brcm_iovar_get("event_msgs_ext", ext, sizeof(ext))) {
        u8 len = ext[2] ? ext[2] : 27; /* 27 = BRCMF_WCC_E_LAST (213) bits */
        if (len > 32)
            len = 32;
        memset(ext, 0, sizeof(ext));
        for (u32 i = 0; i < sizeof(wanted); i++)
            if (wanted[i] / 8 < len)
                ext[4 + wanted[i] / 8] |= 1 << (wanted[i] % 8);
        ext[0] = 1;
        ext[1] = 3; /* EVENTMSGS_SET_MASK */
        ext[2] = len;
        int ret = brcm_iovar_set("event_msgs_ext", ext, 4 + len);
        printf("wlan: event_msgs_ext (%u bytes): %s\n", len, ret ? "failed" : "set");
        if (!ret)
            return;
    }
    u8 mask[18];
    memset(mask, 0, sizeof(mask));
    for (u32 i = 0; i < sizeof(wanted); i++)
        mask[wanted[i] / 8] |= 1 << (wanted[i] % 8);
    printf("wlan: event_msgs: %s\n", brcm_iovar_set("event_msgs", mask, sizeof(mask)) ? "failed" : "set");
}

/* common.c brcmf_c_set_joinpref_default: pick by RSSI, 5 GHz gets an 8 dB boost */
static void set_joinpref_default(void)
{
    static const u8 pref[] = {
        4, 2, 8, 1, /* BRCMF_JOIN_PREF_RSSI_DELTA, len 2, BRCMF_JOIN_PREF_RSSI_BOOST, 5 GHz */
        1, 2, 0, 0, /* BRCMF_JOIN_PREF_RSSI, len 2 */
    };
    if (brcm_iovar_set("join_pref", pref, sizeof(pref)))
        printf("wlan: join_pref failed\n");
}

static struct brcm_caps caps;

const struct brcm_caps *brcm_caps(void)
{
    return &caps;
}

/* feature.c brcmf_feat_firmware_capabilities: whole words of the "cap" string */
static bool cap_word(const char *cap, const char *w)
{
    u32 n = strlen(w);
    for (const char *p = cap; *p;) {
        while (*p == ' ' || *p == '\n')
            p++;
        const char *e = p;
        while (*e && *e != ' ' && *e != '\n')
            e++;
        if ((u32)(e - p) == n && !memcmp(p, w, n))
            return true;
        p = e;
    }
    return false;
}

static void read_caps(void)
{
    static char cap[512];
    memset(cap, 0, sizeof(cap));
    if (brcm_iovar_get("cap", cap, sizeof(cap) - 1)) {
        printf("wlan: no capability string (cap): no WPA3 (SAE)\n");
        cap[0] = 0;
    }
    cap[sizeof(cap) - 1] = 0;
    for (char *p = cap; *p; p++)
        if (*p == '\n' || *p == '\r')
            *p = ' ';
    caps.sae = cap_word(cap, "sae");
    caps.sae_ext = cap_word(cap, "sae_ext");
    u32 v = 0;
    caps.mfp = !brcm_iovar_int_get("mfp", &v);
    caps.fwsup = !brcm_iovar_int_get("sup_wpa", &v);
    /* scan_ver: struct brcmf_scan_version_le {version, length, scan_ver_major} */
    u8 sv[6];
    memset(sv, 0, sizeof(sv));
    caps.scan_ver = 1;
    if (!brcm_iovar_get("scan_ver", sv, sizeof(sv))) {
        u16 major = sv[4] | (sv[5] << 8);
        if (major >= 2 && major <= 4)
            caps.scan_ver = major;
        else if (major > 4)
            printf("wlan: scan interface v%u is newer than Linux knows; using v1\n", major);
    }
    if (cap[0])
        printf("wlan: cap: %.300s\n", cap);
    printf("wlan: firmware security: WPA3-SAE %s, PMF (802.11w) %s, firmware supplicant %s, "
           "scan interface v%u\n",
           caps.sae && caps.mfp ? "yes" : caps.sae ? "no (SAE without PMF)" : "no",
           caps.mfp ? "yes" : "no", caps.fwsup ? "yes" : "no", caps.scan_ver);
    if (!caps.fwsup)
        printf("wlan: no firmware supplicant (sup_wpa): WPA2/WPA3 joins will not work\n");
}

int brcm_dongle_init(const struct brcm_fw_set *fw)
{
    fw_up = false;

    /* ---- common.c brcmf_c_preinit_dcmds ---- */
    u8 mac[6];
    memcpy(mac, &fw->mac, 6);
    bool have_mac = mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5];
    if (have_mac && brcm_iovar_set("cur_etheraddr", mac, 6))
        printf("wlan: setting the MAC failed\n");
    memset(mac, 0, sizeof(mac));
    if (brcm_iovar_get("cur_etheraddr", mac, 6)) {
        printf("wlan: no answer to the first ioctl (cur_etheraddr): the control path is not "
               "working\n");
        return -1;
    }
    printf("wlan: MAC %02x:%02x:%02x:%02x:%02x:%02x%s\n", mac[0], mac[1], mac[2], mac[3], mac[4],
           mac[5], have_mac ? " (from the ADT)" : "");
    memcpy(brcm_mac, mac, 6);

    u32 rev[17];
    memset(rev, 0, sizeof(rev));
    if (!brcm_ioctl(C_GET_REVINFO, rev, sizeof(rev), NULL))
        printf("wlan: revinfo: chip %x rev %u, board 0x%x/0x%x rev 0x%x, radio 0x%x, phy %u/%u, "
               "ucode 0x%x\n",
               rev[11], rev[3], rev[5], rev[6], rev[7], rev[2], rev[12], rev[13], rev[9]);

    if (fw->clm && fw->clm_len)
        download_blob("clmload", "clmload_status", (const u8 *)fw->clm, fw->clm_len);
    else
        printf("wlan: no CLM blob: the firmware may allow only a few channels\n");
    if (fw->txcap && fw->txcap_len)
        download_blob("txcapload", "txcapload_status", (const u8 *)fw->txcap, fw->txcap_len);
    if (fw->cal && fw->cal_len)
        download_blob("calload", "calload_status", (const u8 *)fw->cal, fw->cal_len);
    else
        printf("wlan: no calibration blob (ADT wifi-calibration-msf)\n");

    log_string_iovar("ver");
    log_string_iovar("clmver");
    if (brcm_iovar_int_set("mpc", 1))
        printf("wlan: mpc failed\n");
    set_joinpref_default();
    cmd_int_set(C_SET_SCAN_CHANNEL_TIME, 40);
    cmd_int_set(C_SET_SCAN_UNASSOC_TIME, 40);
    brcm_iovar_int_set("txbf", 1); /* errors ignored, as in Linux */

    /* ---- feature.c brcmf_feat_attach: capabilities, join interface version ---- */
    read_caps();
    u8 jv[8];
    memset(jv, 0, sizeof(jv));
    if (!brcm_iovar_get("join_ver", jv, sizeof(jv))) {
        join_version = jv[4] | (jv[5] << 8);
        printf("wlan: join interface version %u (join_ver)%s\n", join_version,
               join_version > 1 ? ": newer than Linux knows, using v1 layout" : "");
    } else {
        u16 wv[8];
        memset(wv, 0, sizeof(wv));
        join_version = 0;
        if (!brcm_iovar_get("wlc_ver", wv, sizeof(wv))) {
            u16 major = wv[6], minor = wv[7];
            if ((major == 14 && (minor == 2 || minor == 4)) || (major == 16 && minor >= 1) ||
                major >= 17)
                join_version = 1;
            printf("wlan: wlc_ver %u.%u -> join interface version %u\n", major, minor,
                   join_version);
        }
    }

    /* ---- fweh.c events ---- */
    enable_events();

    char cc[12];
    memset(cc, 0, sizeof(cc));
    if (!brcm_iovar_get("country", cc, sizeof(cc)))
        printf("wlan: country %.4s rev %d (%.4s)\n", cc, *(s32 *)(cc + 4), cc + 8);

    /* ---- cfg80211.c brcmf_config_dongle (interface up) ---- */
    int ret = cmd_int_set(C_UP, 0);
    printf("wlan: interface up: %s\n", ret ? "failed" : "OK");
    if (ret)
        return -1;
    cmd_int_set(C_SET_SCAN_CHANNEL_TIME, 40);
    cmd_int_set(C_SET_SCAN_UNASSOC_TIME, 40);
    cmd_int_set(C_SET_SCAN_PASSIVE_TIME, 120);
    if (cmd_int_set(C_SET_PM, PM_FAST))
        printf("wlan: power save mode failed\n");
    if (cmd_int_set(C_SET_INFRA, 1))
        printf("wlan: infrastructure mode failed\n");
    if (cmd_int_set(C_SET_FAKEFRAG, 1))
        printf("wlan: frameburst failed\n");
    /* core.c _brcmf_set_multicast_list: Windows' multicast list does not reach m1n1 (no
       virtio control queue), so the firmware passes all multicast (IPv6 ND, mDNS, LLMNR) */
    if (brcm_iovar_int_set("allmulti", 1))
        printf("wlan: allmulti failed\n");
    fw_up = true;
    return 0;
}

/* ---------- join ---------- */

static void put_le16(u8 *p, u16 v)
{
    p[0] = v;
    p[1] = v >> 8;
}

static void put_le32(u8 *p, u32 v)
{
    put_le16(p, v);
    put_le16(p + 2, v >> 16);
}

static u16 get_le16(const u8 *p)
{
    return p[0] | (p[1] << 8);
}

static u32 get_le32(const u8 *p)
{
    return get_le16(p) | ((u32)get_le16(p + 2) << 16);
}

/* cfg80211.c: a join on a known channel scans only that channel, with these dwell times */
#define JOIN_ACTIVE_DWELL_MS  320
#define JOIN_PASSIVE_DWELL_MS 400
#define JOIN_PROBE_INTERVAL_MS 20

/* assoc params (v0: bssid, bssid_cnt, chanspec_num, list; v1: version + flags first) */
static u32 put_assoc(u8 *b, const u8 *bssid, u16 chanspec, u8 version)
{
    u32 o = 0;
    if (version >= 1) {
        put_le16(b, 1); /* assoc params version */
        o = 4;
    }
    if (bssid)
        memcpy(b + o, bssid, 6);
    else
        memset(b + o, 0xff, 6); /* any BSSID */
    o += 6 + 2;                 /* bssid_cnt 0 */
    if (chanspec) {
        put_le32(b + o, 1); /* chanspec_num */
        put_le16(b + o + 4, chanspec);
        return o + 4 + 4; /* list entry + pad */
    }
    return o + 4; /* chanspec_num 0: all channels */
}

/* brcmf_ssid_le (36) + brcmf_join_scan_params_le (20) + assoc params (v0 12, v1 16 [+4]) */
static u32 build_ext_join(u8 *b, const struct brcm_join_req *r, u8 version)
{
    u32 o = 0;
    memset(b, 0, 128);
    if (version >= 1) {
        put_le16(b, 1);
        o = 4;
    }
    put_le32(b + o, r->ssid_len);
    memcpy(b + o + 4, r->ssid, r->ssid_len);
    o += 36;
    b[o] = 0; /* scan_type default */
    if (r->chanspec) {
        put_le32(b + o + 4, JOIN_ACTIVE_DWELL_MS / JOIN_PROBE_INTERVAL_MS); /* nprobes */
        put_le32(b + o + 8, JOIN_ACTIVE_DWELL_MS);
        put_le32(b + o + 12, JOIN_PASSIVE_DWELL_MS);
    } else {
        put_le32(b + o + 4, 0xffffffff);  /* nprobes */
        put_le32(b + o + 8, 0xffffffff);  /* active_time */
        put_le32(b + o + 12, 0xffffffff); /* passive_time */
    }
    put_le32(b + o + 16, 0xffffffff); /* home_time */
    o += 20;
    return o + put_assoc(b + o, r->bssid, r->chanspec, version);
}

/* brcmf_join_params: ssid + assoc params (no scan params), for WLC_SET_SSID */
static u32 build_join(u8 *b, const struct brcm_join_req *r, u8 version)
{
    memset(b, 0, 128);
    put_le32(b, r->ssid_len);
    memcpy(b + 4, r->ssid, r->ssid_len);
    return 36 + put_assoc(b + 36, r->bssid, r->chanspec, version);
}

static int set_pmk(const u8 *key, u32 len, u16 flags)
{
    /* brcmf_wsec_pmk_le as in the Asahi tree: key_len, flags, key[256], opt_len */
    static u8 pmk[2 + 2 + 256 + 2];
    memset(pmk, 0, sizeof(pmk));
    put_le16(pmk, len);
    put_le16(pmk + 2, flags);
    memcpy(pmk + 4, key, len);
    int ret = brcm_ioctl(C_SET_WSEC_PMK, pmk, sizeof(pmk), NULL);
    memset(pmk, 0, sizeof(pmk)); /* no key material left in the staging buffer */
    return ret;
}

/*
 * The SAE password. wcc/core.c (Apple/Broadcom firmware) hands it over like a WPA2
 * passphrase (WSEC_PMK with BRCMF_WSEC_PASSPHRASE); cyw/core.c uses the "sae_password"
 * iovar (struct brcmf_wsec_sae_pwd_le). The first that the firmware takes wins.
 */
static int set_sae_password(const char *pass, u32 len)
{
    int ret = set_pmk((const u8 *)pass, len, WSEC_PASSPHRASE);
    if (!ret)
        return 0;
    static u8 pwd[2 + 256];
    memset(pwd, 0, sizeof(pwd));
    put_le16(pwd, len);
    memcpy(pwd + 2, pass, len);
    int ret2 = brcm_iovar_set("sae_password", pwd, sizeof(pwd));
    memset(pwd, 0, sizeof(pwd));
    printf("wlan: SAE password through WSEC_PMK refused (%d); sae_password iovar: %s\n", ret,
           ret2 ? "refused too" : "OK");
    return ret2;
}

/* fweh.h BRCMF_E_STATUS_NO_NETWORKS / BRCMF_E_STATUS_FWSUP_TIMEOUT */
#define STATUS_NO_NETWORKS 3
#define FWSUP_TIMEOUT      7

const char *brcm_sec_name(enum brcm_sec sec)
{
    switch (sec) {
        case BRCM_SEC_SAE: return "WPA3-SAE";
        case BRCM_SEC_PSK_PASSPHRASE: return "WPA2-PSK, passphrase";
        default: return "WPA2-PSK";
    }
}

static struct {
    bool active;
    enum brcm_sec sec;
    enum brcm_join_fail fail;
    u64 t0;
    u32 timeout_ms;
} js;

/* cfg80211.c brcmf_set_wpa_version, brcmf_set_auth_type, brcmf_set_wsec_mode,
   brcmf_set_key_mgmt, then the firmware supplicant part of brcmf_cfg80211_connect */
static int security_setup(const struct brcm_join_req *r)
{
    int err = 0;
    u32 wsec = AES_ENABLED | (r->group_tkip ? TKIP_ENABLED : 0);
    if (r->sec == BRCM_SEC_SAE) {
        err |= brcm_iovar_int_set("wpa_auth", WPA3_AUTH_SAE_PSK) ? 2 : 0;
        err |= brcm_iovar_int_set("auth", AUTH_SAE) ? 4 : 0;
        err |= brcm_iovar_int_set("wsec", wsec) ? 8 : 0;
        if (caps.mfp) /* SAE needs PMF: capable, or required when the AP requires it */
            err |= brcm_iovar_int_set("mfp", r->mfp ? r->mfp : MFP_CAPABLE) ? 16 : 0;
        err |= brcm_iovar_int_set("wpa_auth", WPA3_AUTH_SAE_PSK) ? 32 : 0;
        err |= brcm_iovar_int_set("sup_wpa", 1) ? 64 : 0;
        /* "clean up user-space RSNE": the firmware builds the RSN element for SAE */
        err |= brcm_iovar_set("wpaie", NULL, 0) ? 1 : 0;
        if (err)
            printf("wlan: some security settings failed (mask 0x%x)\n", err);
        if (set_sae_password(r->pass, r->pass_len)) {
            printf("wlan: the firmware took no SAE password\n");
            return -1;
        }
        return 0;
    }
    /* RSN IE for WPA2-PSK/CCMP the way wpa_supplicant builds it (pmf off, no PMKID) */
    u8 rsn_ie[] = {0x30, 0x14, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00,
                   0x0f, 0xac, 0x04, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x02, 0x00, 0x00};
    if (r->group_tkip)
        rsn_ie[7] = 0x02; /* group cipher TKIP (mixed WPA/WPA2 network), pairwise CCMP */
    err |= brcm_iovar_set("wpaie", rsn_ie, sizeof(rsn_ie)) ? 1 : 0;
    err |= brcm_iovar_int_set("wpa_auth", WPA2_AUTH_PSK | WPA2_AUTH_UNSPECIFIED) ? 2 : 0;
    err |= brcm_iovar_int_set("auth", 0) ? 4 : 0; /* open system */
    err |= brcm_iovar_int_set("wsec", wsec) ? 8 : 0; /* pairwise | group */
    if (caps.mfp)
        err |= brcm_iovar_int_set("mfp", MFP_NONE) ? 16 : 0; /* our RSN IE: no MFPC/MFPR */
    err |= brcm_iovar_int_set("wpa_auth", WPA2_AUTH_PSK) ? 32 : 0;
    err |= brcm_iovar_int_set("sup_wpa", 1) ? 64 : 0; /* firmware 4-way handshake */
    if (err)
        printf("wlan: some security settings failed (mask 0x%x)\n", err);
    bool pp = r->sec == BRCM_SEC_PSK_PASSPHRASE;
    int ret = pp ? set_pmk((const u8 *)r->pass, r->pass_len, WSEC_PASSPHRASE)
                 : set_pmk(r->pmk, 32, 0);
    if (ret) {
        printf("wlan: WSEC_PMK (%s) failed: %d\n", pp ? "passphrase" : "PMK", ret);
        return -1;
    }
    return 0;
}

int brcm_join_start(const struct brcm_join_req *r, u32 timeout_ms)
{
    js.active = false;
    js.fail = BRCM_JF_SETUP;
    js.sec = r->sec;
    if (!fw_up || !r->ssid_len || r->ssid_len > 32)
        return -1;
    if ((r->sec == BRCM_SEC_PSK && !r->pmk) ||
        (r->sec != BRCM_SEC_PSK && (!r->pass || !r->pass_len || r->pass_len > 63)))
        return -1;
    if (security_setup(r))
        return -1;

    brcm_link_clear();
    static u8 jp[128];
    u32 n = build_ext_join(jp, r, join_version);
    int ret = brcm_iovar_set("join", jp, n);
    if (ret) {
        printf("wlan: join iovar (v%u) failed: %d, trying SET_SSID\n", join_version, ret);
        n = build_join(jp, r, join_version);
        ret = brcm_ioctl(C_SET_SSID, jp, n, NULL);
        if (ret) {
            printf("wlan: SET_SSID failed: %d\n", ret);
            return -1;
        }
    }
    js.active = true;
    js.fail = BRCM_JF_NONE;
    js.t0 = get_ticks();
    js.timeout_ms = timeout_ms;
    return 0;
}

/* cfg80211.c brcmf_is_linkup with the firmware supplicant: SET_SSID success + keyed */
int brcm_join_poll(void)
{
    if (!js.active)
        return js.fail == BRCM_JF_NONE ? BRCM_JOIN_OK : BRCM_JOIN_FAILED;
    const struct brcm_link *l = brcm_link_state();
    bool assoc_ok = l->link || (l->assoc_done && l->assoc_status == 0);
    enum brcm_join_fail f = BRCM_JF_NONE;
    if (l->keyed && assoc_ok) {
        js.active = false;
        return BRCM_JOIN_OK;
    }
    if (l->fw_halted)
        f = BRCM_JF_FW;
    else if (l->assoc_done && l->assoc_status == STATUS_NO_NETWORKS)
        f = BRCM_JF_NOT_FOUND;
    else if (l->auth_done && l->auth_status != 0 && l->auth_status != 6 /* unsolicited */)
        f = BRCM_JF_AUTH;
    else if (l->assoc_done && l->assoc_status != 0)
        f = js.sec == BRCM_SEC_SAE && l->auth_done && l->auth_status ? BRCM_JF_AUTH : BRCM_JF_ASSOC;
    else if (l->sup_status == FWSUP_TIMEOUT)
        f = BRCM_JF_HANDSHAKE;
    else if (ticks_to_msecs(get_ticks() - js.t0) >= js.timeout_ms)
        f = BRCM_JF_TIMEOUT;
    if (f == BRCM_JF_NONE)
        return BRCM_JOIN_PENDING;
    js.active = false;
    js.fail = f;
    return BRCM_JOIN_FAILED;
}

enum brcm_join_fail brcm_join_failure(void)
{
    return js.fail;
}

const char *brcm_join_failure_str(enum brcm_join_fail f, enum brcm_sec sec)
{
    switch (f) {
        case BRCM_JF_NONE: return "no failure";
        case BRCM_JF_SETUP: return "the firmware refused the security settings or the join";
        case BRCM_JF_NOT_FOUND:
            return "not found (out of range, hidden, 6 GHz only, or not with this security)";
        case BRCM_JF_AUTH:
            return sec == BRCM_SEC_SAE ? "SAE authentication failed (wrong password?)"
                                       : "authentication refused by the access point";
        case BRCM_JF_ASSOC: return "association refused by the access point";
        case BRCM_JF_HANDSHAKE: return "handshake timeout (wrong password?)";
        case BRCM_JF_TIMEOUT: return "no answer in time";
        case BRCM_JF_FW: return "firmware halted";
    }
    return "?";
}

void brcm_disassoc(void)
{
    brcm_ioctl(C_DISASSOC, NULL, 0, NULL);
}

void brcm_log_connected(const u8 *ssid, u32 ssid_len, enum brcm_sec sec)
{
    const struct brcm_link *l = brcm_link_state();
    u8 bssid[6];
    memset(bssid, 0, sizeof(bssid));
    brcm_ioctl(C_GET_BSSID, bssid, 6, NULL);
    s32 rssi = 0;
    brcm_get_rssi(&rssi);
    u16 cs = 0;
    char ch[32] = "?";
    if (!brcm_get_chanspec(&cs))
        brcm_chanspec_str(cs, ch, sizeof(ch));
    printf("wlan: CONNECTED to %02x:%02x:%02x:%02x:%02x:%02x, RSSI %d dBm, %lu frames received "
           "so far; \"%.*s\" %s, channel %s\n",
           bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5], rssi,
           (unsigned long)l->rx_frames, (int)ssid_len, ssid, brcm_sec_name(sec), ch);
}

static int join_wait(const struct brcm_join_req *r, u32 timeout_ms)
{
    if (brcm_join_start(r, timeout_ms))
        return -1;
    for (;;) {
        brcm_poll();
        int st = brcm_join_poll();
        if (st == BRCM_JOIN_OK)
            return 0;
        if (st == BRCM_JOIN_FAILED) {
            if (brcm_join_failure() == BRCM_JF_TIMEOUT)
                printf("wlan: join timed out after %u ms\n", timeout_ms);
            return -1;
        }
        udelay(100);
    }
}

int brcm_join(const u8 *ssid, u32 ssid_len, const u8 *pmk, const char *pass, u32 pass_len)
{
    if (!fw_up) {
        printf("wlan: firmware not initialised, cannot join\n");
        return -1;
    }
    if (!ssid_len || ssid_len > 32)
        return -1;
    printf("wlan: joining \"%.*s\" (WPA2-PSK, firmware supplicant)\n", (int)ssid_len, ssid);
    struct brcm_join_req r = {
        .ssid = ssid, .ssid_len = ssid_len, .pmk = pmk, .sec = BRCM_SEC_PSK};
    int ret = join_wait(&r, 15000);
    const struct brcm_link *l0 = brcm_link_state();
    bool not_found = l0->assoc_done && l0->assoc_status == STATUS_NO_NETWORKS;
    if (not_found)
        printf("wlan: \"%.*s\" was not found (out of range, hidden, 6 GHz only or not WPA2)\n",
               (int)ssid_len, ssid);
    if (ret && !not_found && pass && pass_len >= 8 && pass_len <= 63 && !l0->fw_halted) {
        printf("wlan: no key with the PMK; retrying with the passphrase (firmware computes the "
               "PMK)\n");
        brcm_disassoc();
        mdelay(200);
        r.sec = BRCM_SEC_PSK_PASSPHRASE;
        r.pass = pass;
        r.pass_len = pass_len;
        ret = join_wait(&r, 15000);
    }
    const struct brcm_link *l = brcm_link_state();
    if (!ret) {
        brcm_log_connected(ssid, ssid_len, r.sec);
    } else {
        printf("wlan: join failed: link %u, keyed %u, SET_SSID status %u%s, supplicant status "
               "%u, last reason %u\n",
               l->link, l->keyed, l->assoc_status, l->assoc_done ? "" : " (no event)",
               l->sup_status, l->last_reason);
        brcm_console_poll();
    }
    return ret;
}

/* ---------- escan ---------- */

#define ESCAN_ACTION_START 1
#define ESCAN_SYNC_BASE    0x1234
#define ESCAN_TIMEOUT_MS   12000
#define STATUS_PARTIAL     8
#define DOT11_BSSTYPE_ANY  2
#define SCAN_MAX_SSIDS     10
#define CAP_PRIVACY        0x0010
#define CAP_IBSS           0x0002

static struct brcm_bss scan_res[BRCM_SCAN_MAX];
static u32 scan_n, scan_events, scan_dropped;
static int scan_state = BRCM_SCAN_IDLE;
static u16 scan_sync;
static u64 scan_t0;
static u16 escan_version; /* the escan layout that the firmware took last (0: none yet) */
static bool mpc_restore;  /* mpc back on after the scan (never an ioctl from an event) */
static u16 scan_seq;

/* RSN element (802.11-2020 9.4.2.24): ciphers, AKMs, capabilities */
static void parse_rsn(struct brcm_bss *b, const u8 *ie, u32 len)
{
    b->rsn = true;
    if (len < 2 + 4)
        return;
    const u8 *p = ie + 2, *end = ie + len;
    p += 2; /* version */
    if (end - p < 4)
        return;
    b->group_tkip = !memcmp(p, "\x00\x0f\xac\x02", 4);
    p += 4;
    if (end - p < 2)
        return;
    u32 n = get_le16(p);
    p += 2;
    for (u32 i = 0; i < n && end - p >= 4; i++, p += 4)
        if (!memcmp(p, "\x00\x0f\xac\x04", 4))
            b->ccmp = true;
    if (end - p < 2)
        return;
    n = get_le16(p);
    p += 2;
    for (u32 i = 0; i < n && end - p >= 4; i++, p += 4) {
        if (memcmp(p, "\x00\x0f\xac", 3)) {
            b->akm |= BRCM_AKM_OTHER;
            continue;
        }
        switch (p[3]) {
            case 2: b->akm |= BRCM_AKM_PSK; break;
            case 8: b->akm |= BRCM_AKM_SAE; break;
            case 6: b->akm |= BRCM_AKM_PSK_SHA256; break;
            case 4: b->akm |= BRCM_AKM_FT_PSK; break;
            case 9: b->akm |= BRCM_AKM_FT_SAE; break;
            case 1: case 3: case 5: case 11: case 12: case 13: b->akm |= BRCM_AKM_8021X; break;
            default: b->akm |= BRCM_AKM_OTHER;
        }
    }
    if (end - p < 2)
        return;
    u16 rsn_caps = get_le16(p);
    b->mfpc = (rsn_caps & 0x80) != 0; /* bit 7: MFPC */
    b->mfpr = (rsn_caps & 0x40) != 0; /* bit 6: MFPR */
}

static void parse_ies(struct brcm_bss *b, const u8 *ie, u32 len)
{
    while (len >= 2 && (u32)ie[1] + 2 <= len) {
        u8 id = ie[0], l = ie[1];
        if (id == 48)
            parse_rsn(b, ie, l + 2);
        else if (id == 221 && l >= 4 && !memcmp(ie + 2, "\x00\x50\xf2\x01", 4))
            b->wpa1 = true;
        len -= l + 2;
        ie += l + 2;
    }
}

/* one brcmf_escan_result_le (buflen, version, sync_id, bss_count, bss_info) */
void brcm_escan_event(const struct brcm_event *ev)
{
    scan_events++;
    if (scan_state != BRCM_SCAN_RUNNING)
        return;
    if (ev->status != STATUS_PARTIAL) {
        /* the scan ended: success, or aborted/failed (what came so far is kept); the end of
           an older, timed-out scan does not end this one */
        if (ev->datalen >= 12 && get_le16(ev->data + 8) != scan_sync)
            return;
        if (ev->status != 0)
            printf("wlan: scan ended with status %u\n", ev->status);
        scan_state = BRCM_SCAN_DONE;
        mpc_restore = true;
        return;
    }
    const u8 *d = ev->data;
    u32 dlen = ev->datalen;
    if (dlen < 12 + 128)
        return;
    u32 buflen = get_le32(d);
    /* cfg80211.c brcmf_cfg80211_escan_handler: buflen at least the whole escan result
       (12 + bss_info), at most the event data. Without the lower bound a buflen under 12
       made "buflen - 12" below wrap, so any bss_info length passed and the IE walk ran
       off the end of the event buffer by up to 4 GiB (dongle-controlled) */
    if (buflen < 12 + 128 || buflen > dlen || get_le16(d + 8) != scan_sync ||
        get_le16(d + 10) != 1)
        return; /* another scan's result, or a malformed one */
    const u8 *bi = d + 12;
    u32 bilen = get_le32(bi + 4);
    if (bilen < 128 || bilen > buflen - 12)
        return;
    u16 cap = get_le16(bi + 16);
    if (cap & CAP_IBSS)
        return;
    struct brcm_bss b;
    memset(&b, 0, sizeof(b));
    memcpy(b.bssid, bi + 8, 6);
    u8 sl = bi[18];
    if (sl > 32)
        sl = 32;
    bool zero = true;
    for (u32 i = 0; i < sl; i++)
        zero &= bi[19 + i] == 0;
    b.ssid_len = zero ? 0 : sl; /* hidden: empty or zeroed SSID */
    memcpy(b.ssid, bi + 19, b.ssid_len);
    b.chanspec = get_le16(bi + 72);
    b.rssi = (s16)get_le16(bi + 78);
    b.privacy = (cap & CAP_PRIVACY) != 0;
    u32 ie_off = get_le16(bi + 116), ie_len = get_le32(bi + 120);
    if (ie_off >= 128 && ie_off <= bilen && ie_len <= bilen - ie_off)
        parse_ies(&b, bi + ie_off, ie_len);

    /* brcmf_compare_update_same_bss: one entry per BSSID (and band), strongest RSSI kept,
       a directed probe response's SSID replaces a hidden beacon's empty one */
    for (u32 i = 0; i < scan_n; i++) {
        struct brcm_bss *o = &scan_res[i];
        if (memcmp(o->bssid, b.bssid, 6) || ((o->chanspec ^ b.chanspec) & 0xc000))
            continue;
        if (!o->ssid_len && b.ssid_len) {
            o->ssid_len = b.ssid_len;
            memcpy(o->ssid, b.ssid, b.ssid_len);
        }
        if (b.rssi > o->rssi)
            o->rssi = b.rssi;
        return;
    }
    if (scan_n < BRCM_SCAN_MAX)
        scan_res[scan_n++] = b;
    else
        scan_dropped++;
}

/* brcmf_scan_params_le (v1, 64 bytes) or _v2/_v3 (72) / _v4 (76) + SSID list */
static u32 build_escan(u8 *b, u16 version, const u8 (*ssids)[32], const u8 *lens, u32 n)
{
    u32 o = 8, fixed;
    memset(b, 0, 8 + 76 + SCAN_MAX_SSIDS * 36);
    put_le32(b, version);
    put_le16(b + 4, ESCAN_ACTION_START);
    put_le16(b + 6, scan_sync);
    u8 *p = b + o;
    u32 t; /* offset of scan_type .. channel_num in the params */
    if (version < 2) {
        /* ssid_le (36), bssid, bss_type (s8), scan_type (u8) */
        memset(p + 36, 0xff, 6);
        p[42] = DOT11_BSSTYPE_ANY;
        p[43] = 0; /* active */
        t = 44;
        fixed = 64;
    } else {
        fixed = version >= 4 ? 76 : 72;
        put_le16(p, version);
        put_le16(p + 2, fixed);
        memset(p + 40, 0xff, 6);
        p[46] = DOT11_BSSTYPE_ANY;
        p[47] = 0; /* PAD / ssid_type */
        put_le32(p + 48, 0); /* scan_type: active */
        t = version >= 4 ? 56 : 52; /* v4: scan_type_ext before nprobes */
    }
    put_le32(p + t, 0xffffffff);      /* nprobes */
    put_le32(p + t + 4, 0xffffffff);  /* active_time */
    put_le32(p + t + 8, 0xffffffff);  /* passive_time */
    put_le32(p + t + 12, 0xffffffff); /* home_time */
    /* channel_num: no channels (all), n SSIDs after the (empty) channel list */
    put_le32(p + t + 16, (n << 16) | 0);
    u8 *sp = p + fixed;
    for (u32 i = 0; i < n; i++, sp += 36) {
        put_le32(sp, lens[i]);
        memcpy(sp + 4, ssids[i], lens[i]);
    }
    return 8 + fixed + n * 36;
}

int brcm_escan_start(const u8 (*ssids)[32], const u8 *ssid_lens, u32 n)
{
    static u8 req[8 + 76 + SCAN_MAX_SSIDS * 36];
    /* cfg80211 puts the wildcard SSID first; then the saved (maybe hidden) networks */
    static u8 all[SCAN_MAX_SSIDS][32], lens[SCAN_MAX_SSIDS];
    u32 k = 0;
    memset(all, 0, sizeof(all));
    lens[k++] = 0;
    for (u32 i = 0; i < n && k < SCAN_MAX_SSIDS; i++) {
        lens[k] = ssid_lens[i] > 32 ? 32 : ssid_lens[i];
        memcpy(all[k], ssids[i], lens[k]);
        k++;
    }
    scan_n = scan_dropped = 0;
    scan_sync = ESCAN_SYNC_BASE + ++scan_seq;
    if (!fw_up)
        return -1;
    brcm_iovar_int_set("mpc", 0); /* brcmf_scan_config_mpc: no power saving while scanning */
    u16 v = escan_version ? escan_version : (caps.scan_ver ? caps.scan_ver : 1);
    u32 len = build_escan(req, v, (const u8(*)[32])all, lens, k);
    /* running before the request (cfg80211.c sets SCAN_STATUS_BUSY first): the first
       results can come in the same control ring drain as the iovar's own completion */
    scan_state = BRCM_SCAN_RUNNING;
    scan_t0 = get_ticks();
    int ret = brcm_iovar_set("escan", req, len);
    if (ret && v != 1) {
        printf("wlan: escan v%u refused (%d), trying v1\n", v, ret);
        v = 1;
        len = build_escan(req, v, (const u8(*)[32])all, lens, k);
        ret = brcm_iovar_set("escan", req, len);
    }
    if (ret) {
        printf("wlan: escan refused (%d)\n", ret);
        brcm_iovar_int_set("mpc", 1);
        scan_state = BRCM_SCAN_FAILED;
        return -1;
    }
    escan_version = v;
    return 0;
}

int brcm_escan_poll(void)
{
    if (scan_state == BRCM_SCAN_RUNNING && ticks_to_msecs(get_ticks() - scan_t0) > ESCAN_TIMEOUT_MS) {
        printf("wlan: scan not finished after %u ms; using %u results\n", ESCAN_TIMEOUT_MS,
               scan_n);
        scan_state = BRCM_SCAN_DONE;
        scan_sync++; /* stragglers of this scan are not taken any more */
        mpc_restore = true;
    }
    if (mpc_restore) {
        mpc_restore = false;
        brcm_iovar_int_set("mpc", 1);
    }
    return scan_state;
}

const struct brcm_bss *brcm_escan_results(u32 *n)
{
    *n = scan_n;
    return scan_res;
}

void brcm_chanspec_str(u16 cs, char *buf, u32 len)
{
    /* d11ac/ax chanspec: channel in bits 0-7, band in 14-15 (0 2.4, 3 5, 2 6 GHz) */
    u32 ch = cs & 0xff, band = (cs >> 14) & 3;
    const char *b = band == 0 ? "2.4 GHz" : band == 3 ? "5 GHz" : band == 2 ? "6 GHz" : "?";
    bool dfs = band == 3 && ch >= 52 && ch <= 144;
    snprintf(buf, len, "%u (%s%s)", ch, b, dfs ? ", DFS" : "");
}

/* ---------- link quality ---------- */

int brcm_get_rssi(s32 *dbm)
{
    s32 scbval[3] = {0}; /* struct brcmf_scb_val_le: val, ea[6] */
    int ret = brcm_ioctl(C_GET_RSSI, scbval, sizeof(scbval), NULL);
    *dbm = ret ? 0 : scbval[0];
    return ret;
}

int brcm_get_rate(u32 *kbps)
{
    u32 rate = 0; /* cfg80211.c brcmf_cfg80211_get_station: 500 kbit/s units */
    int ret = brcm_ioctl(C_GET_RATE, &rate, 4, NULL);
    *kbps = ret ? 0 : rate * 500;
    return ret;
}

int brcm_get_chanspec(u16 *chanspec)
{
    u32 v = 0;
    int ret = brcm_iovar_int_get("chanspec", &v);
    *chanspec = ret ? 0 : v;
    return ret;
}
