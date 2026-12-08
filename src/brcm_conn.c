/* SPDX-License-Identifier: MIT */
/*
 * J613 built-in Wi-Fi: which network to join, and staying joined. What wpa_supplicant and
 * cfg80211 do on Linux on top of brcmfmac, reduced to what m1n1 needs:
 *
 *  - up to BRCM_MAX_NETS saved networks (from the host, `j613 wifi add`);
 *  - a round = one escan (wildcard + directed probes for the saved SSIDs, so hidden
 *    networks answer) and joins of the saved networks seen, strongest first (RSSI, 5/6 GHz
 *    +8 dB like the firmware's join_pref), each with the best security both sides have:
 *    WPA3-SAE when the AP offers SAE and the firmware has SAE + PMF, else WPA2-PSK (PMK,
 *    then the passphrase); a transition (WPA2/WPA3) network falls back to WPA2-PSK when
 *    SAE fails. Saved networks the scan did not see get a direct join by SSID (the
 *    firmware's own join scan: hidden networks on DFS channels, scan trouble); 6 GHz BSSs
 *    are left out (they need SAE hash-to-element, which this does not set up);
 *  - link loss: 2 s for the firmware to get the link back itself (roam), then new rounds
 *    with a growing pause between failed ones (5, 10, 20, 40, 60 s);
 *  - while connected, RSSI / rate / channel every 10 s (logged every 60 s) for the guest's
 *    link speed and `j613 input`.
 *
 * Everything runs from brcm_conn_poll (wlan_poll, every 1 ms while the guest runs) as a
 * state machine; only short ioctls are issued from it, never a wait for an event. Keys stay
 * in this file's static memory for the reconnects (never logged); the guest cannot see m1n1.
 */
#include "brcm.h"
#include "brcm_msgbuf.h"
#ifndef BRCM_HOST_TEST
#include "string.h"
#include "utils.h"
#endif

#define JOIN_TIMEOUT_MS   15000
#define SETTLE_MS         300   /* after a failed attempt: disassociate, let events drain */
#define GRACE_MS          2000  /* link lost: the firmware may get it back itself */
#define SAMPLE_MS         10000 /* link quality sample */
#define SIGNAL_LOG_MS     60000
/* per round: room for every saved network's attempts (plan_bss / plan_blind add at most
   3 each); with 6, two networks with a wrong stored password filled the plan and every
   other saved network in range was never tried, round after round */
#define MAX_ATTEMPTS      (3 * BRCM_MAX_NETS)
#define BAND_BOOST_DB     8     /* common.c brcmf_c_set_joinpref_default: 5 GHz +8 dB */

static const u32 backoff_s[] = {5, 10, 20, 40, 60};

static struct brcm_net nets[BRCM_MAX_NETS];
static u32 nnets;

struct attempt {
    u8 net;
    enum brcm_sec sec;
    u8 mfp;
    bool group_tkip;
    bool targeted; /* BSSID + channel from the scan */
    bool fallback; /* SAE on this BSS failed before: WPA2 on a transition network */
    u8 bssid[6];
    u16 chanspec;
    s16 rssi;
};

enum cstate { C_IDLE, C_WAIT, C_SCANNING, C_JOINING, C_SETTLE, C_CONNECTED, C_LOST };

static struct {
    enum cstate st;
    u64 t; /* C_WAIT: start time; C_SETTLE / C_LOST: since */
    u32 delay_ms;
    u32 failed_rounds; /* in a row */
    u32 rounds_done;   /* rounds that ended without a connection */
    bool reconnecting;
    struct attempt plan[MAX_ATTEMPTS];
    u32 nplan, next;
    struct attempt cur;
    enum brcm_join_fail last_fail;
    s32 last_fail_net;
    u64 last_sample, last_log;
    struct brcm_quality q;
} c;

static u64 ms_since(u64 t)
{
    return ticks_to_msecs(get_ticks() - t);
}

void brcm_conn_set_networks(const struct brcm_net *n, u32 count)
{
    memset(nets, 0, sizeof(nets));
    nnets = 0;
    for (u32 i = 0; i < count && nnets < BRCM_MAX_NETS; i++) {
        if (!n[i].ssid_len || n[i].ssid_len > 32 || n[i].pass_len > 63)
            continue;
        nets[nnets++] = n[i];
    }
    memset(&c, 0, sizeof(c));
    c.st = C_IDLE;
    printf("wlan: %u saved network(s):", nnets);
    for (u32 i = 0; i < nnets; i++)
        printf(" \"%.*s\"", (int)nets[i].ssid_len, nets[i].ssid);
    printf("\n");
}

const struct brcm_quality *brcm_conn_quality(void)
{
    return &c.q;
}

/* ---------- a round: scan, plan, joins ---------- */

static bool band_5_or_6(u16 cs)
{
    return ((cs >> 14) & 3) != 0;
}

static bool sae_possible(const struct brcm_net *n)
{
    const struct brcm_caps *k = brcm_caps();
    return k->sae && k->mfp && n->pass_len >= 1;
}

/*
 * The AKMs a join here can use: plain PSK (00-0f-ac:2, the RSN element security_setup
 * sends with wpa_auth WPA2_AUTH_PSK) and plain SAE (00-0f-ac:8, wpa_auth WPA3_AUTH_SAE_PSK).
 * FT-PSK / FT-SAE (802.11r: AKM 4 / 9, wpa_auth WPA2_AUTH_FT, a mobility domain element)
 * are not set up, so an AP that offers only those refuses the association (invalid AKMP);
 * next to a plain AKM they do not matter.
 */
static bool akm_sae(const struct brcm_bss *b)
{
    return b->akm & BRCM_AKM_SAE;
}

static bool akm_psk(const struct brcm_bss *b)
{
    return b->akm & BRCM_AKM_PSK;
}

/* NULL when we can join this BSS with this network's key; else why not */
static const char *unusable(const struct brcm_bss *b, const struct brcm_net *n)
{
    bool sae = akm_sae(b);
    bool psk = akm_psk(b);
    if (((b->chanspec >> 14) & 3) == 2) /* 6 GHz needs SAE hash-to-element (sae_pwe), not set up here */
        return "6 GHz (not supported here)";
    if (!b->rsn)
        return b->wpa1 ? "WPA1 only (not supported)"
               : b->privacy ? "WEP (not supported)"
                            : "open network (only WPA2/WPA3-Personal is supported)";
    if (!b->ccmp)
        return "no AES-CCMP (TKIP only, not supported)";
    if (!sae && !psk)
        return b->akm & (BRCM_AKM_FT_PSK | BRCM_AKM_FT_SAE) ? "802.11r (FT) only (not supported)"
               : b->akm & BRCM_AKM_8021X ? "enterprise / 802.1X (not supported)"
                                         : "key management not supported (OWE, PSK-SHA256 only, ...)";
    if (!psk && !sae_possible(n))
        return !brcm_caps()->sae ? "WPA3-only, and this firmware has no SAE"
               : !brcm_caps()->mfp ? "WPA3-only, and this firmware has no PMF"
                                   : "WPA3-only, and only a 64-hex-digit key is stored (SAE needs the password)";
    if (!sae && b->mfpr)
        return "WPA2 with PMF required (not supported)";
    return NULL;
}

static void add_attempt(const struct attempt *a)
{
    if (c.nplan < MAX_ATTEMPTS)
        c.plan[c.nplan++] = *a;
}

static void plan_bss(u32 ni, const struct brcm_bss *b)
{
    const struct brcm_net *n = &nets[ni];
    struct attempt a = {.net = ni, .targeted = true, .chanspec = b->chanspec, .rssi = b->rssi,
                        .group_tkip = b->group_tkip};
    memcpy(a.bssid, b->bssid, 6);
    bool sae = akm_sae(b) && sae_possible(n);
    bool psk = akm_psk(b) && !b->mfpr;
    if (sae) {
        a.sec = BRCM_SEC_SAE;
        a.mfp = b->mfpr ? 2 : 1;
        add_attempt(&a);
    }
    if (psk) {
        a.fallback = sae;
        a.mfp = 0;
        a.sec = BRCM_SEC_PSK;
        add_attempt(&a);
        if (n->pass_len) {
            a.sec = BRCM_SEC_PSK_PASSPHRASE;
            add_attempt(&a);
        }
    }
}

static void plan_blind(u32 ni)
{
    const struct brcm_net *n = &nets[ni];
    struct attempt a = {.net = ni, .sec = BRCM_SEC_PSK};
    add_attempt(&a);
    if (n->pass_len) {
        a.sec = BRCM_SEC_PSK_PASSPHRASE;
        add_attempt(&a);
    }
    if (sae_possible(n)) {
        a.sec = BRCM_SEC_SAE;
        a.mfp = 1;
        add_attempt(&a);
    }
}

static void plan_round(void)
{
    u32 nres;
    const struct brcm_bss *res = brcm_escan_results(&nres);
    struct {
        u32 net;
        const struct brcm_bss *b;
        s32 score;
    } cand[BRCM_MAX_NETS];
    u32 ncand = 0;
    bool seen[BRCM_MAX_NETS] = {0};
    u32 hidden = 0;
    for (u32 k = 0; k < nres; k++)
        hidden += !res[k].ssid_len;
    printf("wlan: scan: %u access points (%u hidden)\n", nres, hidden);

    for (u32 i = 0; i < nnets; i++) {
        const struct brcm_bss *best = NULL;
        const char *why = NULL;
        s32 best_score = -1000;
        u32 hits = 0;
        for (u32 k = 0; k < nres; k++) {
            const struct brcm_bss *b = &res[k];
            if (b->ssid_len != nets[i].ssid_len || memcmp(b->ssid, nets[i].ssid, b->ssid_len))
                continue;
            hits++;
            const char *w = unusable(b, &nets[i]);
            if (w) {
                why = w;
                continue;
            }
            s32 score = b->rssi + (band_5_or_6(b->chanspec) ? BAND_BOOST_DB : 0);
            if (!best || score > best_score) {
                best = b;
                best_score = score;
            }
        }
        seen[i] = hits != 0;
        if (best) {
            char ch[32];
            brcm_chanspec_str(best->chanspec, ch, sizeof(ch));
            bool sae = akm_sae(best);
            bool psk = akm_psk(best);
            printf("wlan: scan: \"%.*s\" %d dBm on channel %s, %s, %u access point(s)\n",
                   (int)nets[i].ssid_len, nets[i].ssid, best->rssi, ch,
                   sae && psk ? "WPA2/WPA3 transition" : sae ? "WPA3-SAE" : "WPA2-PSK", hits);
            cand[ncand].net = i;
            cand[ncand].b = best;
            cand[ncand++].score = best_score;
        } else if (hits) {
            printf("wlan: scan: \"%.*s\" skipped: %s\n", (int)nets[i].ssid_len, nets[i].ssid, why);
        }
    }
    /* strongest first */
    for (u32 i = 1; i < ncand; i++)
        for (u32 j = i; j > 0 && cand[j].score > cand[j - 1].score; j--) {
            __typeof__(cand[0]) t = cand[j];
            cand[j] = cand[j - 1];
            cand[j - 1] = t;
        }
    c.nplan = c.next = 0;
    for (u32 i = 0; i < ncand; i++)
        plan_bss(cand[i].net, cand[i].b);
    /* saved networks the scan did not see at all: a direct join by SSID (hidden network on
       a DFS channel where the scan may not probe, or a scan that missed it) */
    for (u32 i = 0; i < nnets; i++)
        if (!seen[i]) {
            printf("wlan: scan: \"%.*s\" not seen (out of range, hidden, or 6 GHz only); "
                   "trying a direct join\n",
                   (int)nets[i].ssid_len, nets[i].ssid);
            plan_blind(i);
        }
}

static void start_round(void)
{
    static u8 ssids[BRCM_MAX_NETS][32], lens[BRCM_MAX_NETS];
    for (u32 i = 0; i < nnets; i++) {
        memcpy(ssids[i], nets[i].ssid, 32);
        lens[i] = nets[i].ssid_len;
    }
    c.nplan = c.next = 0;
    c.last_fail_net = -1;
    if (brcm_escan_start((const u8(*)[32])ssids, lens, nnets) == 0) {
        c.st = C_SCANNING;
        return;
    }
    /* no scan: direct joins in the stored order */
    printf("wlan: no scan; trying the saved networks in order\n");
    for (u32 i = 0; i < nnets; i++)
        plan_blind(i);
    c.st = C_SETTLE; /* -> next attempt */
    c.t = get_ticks();
    c.delay_ms = 0;
}

static void round_failed(void)
{
    c.rounds_done++;
    u32 d = backoff_s[c.failed_rounds < ARRAY_SIZE(backoff_s) ? c.failed_rounds
                                                              : ARRAY_SIZE(backoff_s) - 1];
    c.failed_rounds++;
    printf("wlan: no saved network joined (round %u); next scan in %u s\n", c.failed_rounds, d);
    c.st = C_WAIT;
    c.t = get_ticks();
    c.delay_ms = d * 1000;
}

static void sample_quality(void)
{
    s32 rssi = 0;
    u32 kbps = 0;
    u16 cs = 0;
    c.last_sample = get_ticks();
    if (brcm_get_rssi(&rssi) || brcm_get_rate(&kbps))
        return;
    brcm_get_chanspec(&cs);
    c.q.rssi = rssi;
    c.q.rate_kbps = kbps;
    c.q.chanspec = cs;
    c.q.valid = true;
}

static void log_signal(void)
{
    char ch[32] = "?";
    if (c.q.chanspec)
        brcm_chanspec_str(c.q.chanspec, ch, sizeof(ch));
    c.last_log = get_ticks();
    printf("wlan: signal: RSSI %d dBm%s, rate %u.%u Mbit/s, channel %s, %u reconnect(s)\n",
           c.q.rssi, c.q.rssi < -75 ? " (weak)" : "", c.q.rate_kbps / 1000,
           (c.q.rate_kbps % 1000) / 100, ch, c.q.reconnects);
}

static void connected(void)
{
    const struct brcm_net *n = &nets[c.cur.net];
    brcm_log_connected(n->ssid, n->ssid_len, c.cur.sec);
    if (c.reconnecting) {
        c.q.reconnects++;
        printf("wlan: reconnected (%u so far)\n", c.q.reconnects);
    }
    c.reconnecting = false;
    c.failed_rounds = 0;
    c.st = C_CONNECTED;
    sample_quality();
    log_signal();
}

/* next attempt of the plan, or the end of the round */
static void next_attempt(void)
{
    while (c.next < c.nplan) {
        struct attempt *a = &c.plan[c.next++];
        const struct brcm_net *n = &nets[a->net];
        /* the passphrase only after the PMK got as far as the network (brcm_join's rule) */
        if (a->sec == BRCM_SEC_PSK_PASSPHRASE &&
            (c.last_fail_net != a->net || c.last_fail == BRCM_JF_NOT_FOUND ||
             c.last_fail == BRCM_JF_SETUP))
            continue;
        if (a->sec == BRCM_SEC_PSK_PASSPHRASE)
            printf("wlan: no key with the PMK; retrying with the passphrase (firmware computes "
                   "the PMK)\n");
        else if (a->fallback && c.last_fail_net == a->net)
            printf("wlan: WPA3 (SAE) did not work on \"%.*s\"; falling back to WPA2-PSK "
                   "(transition network)\n",
                   (int)n->ssid_len, n->ssid);
        char ch[32];
        brcm_chanspec_str(a->chanspec, ch, sizeof(ch));
        if (a->targeted)
            printf("wlan: joining \"%.*s\" (%s, firmware supplicant) at "
                   "%02x:%02x:%02x:%02x:%02x:%02x, channel %s, %d dBm\n",
                   (int)n->ssid_len, n->ssid, brcm_sec_name(a->sec), a->bssid[0], a->bssid[1],
                   a->bssid[2], a->bssid[3], a->bssid[4], a->bssid[5], ch, a->rssi);
        else
            printf("wlan: joining \"%.*s\" (%s, firmware supplicant) by name, all channels\n",
                   (int)n->ssid_len, n->ssid, brcm_sec_name(a->sec));
        struct brcm_join_req r = {
            .ssid = n->ssid,
            .ssid_len = n->ssid_len,
            .pmk = n->pmk,
            .pass = n->pass,
            .pass_len = n->pass_len,
            .sec = a->sec,
            .mfp = a->mfp,
            .group_tkip = a->group_tkip,
            .bssid = a->targeted ? a->bssid : NULL,
            .chanspec = a->targeted ? a->chanspec : 0,
        };
        c.cur = *a;
        if (brcm_join_start(&r, JOIN_TIMEOUT_MS) == 0) {
            c.st = C_JOINING;
            return;
        }
        c.last_fail = BRCM_JF_SETUP;
        c.last_fail_net = a->net;
        printf("wlan: join \"%.*s\" (%s) failed: %s\n", (int)n->ssid_len, n->ssid,
               brcm_sec_name(a->sec), brcm_join_failure_str(BRCM_JF_SETUP, a->sec));
    }
    round_failed();
}

static void joining(void)
{
    int st = brcm_join_poll();
    if (st == BRCM_JOIN_PENDING)
        return;
    if (st == BRCM_JOIN_OK) {
        connected();
        return;
    }
    const struct brcm_net *n = &nets[c.cur.net];
    const struct brcm_link *l = brcm_link_state();
    c.last_fail = brcm_join_failure();
    c.last_fail_net = c.cur.net;
    printf("wlan: join \"%.*s\" (%s) failed: %s (SET_SSID status %u%s, auth status %u, "
           "supplicant status %u, reason %u)\n",
           (int)n->ssid_len, n->ssid, brcm_sec_name(c.cur.sec),
           brcm_join_failure_str(c.last_fail, c.cur.sec), l->assoc_status,
           l->assoc_done ? "" : " (no event)", l->auth_status, l->sup_status, l->last_reason);
    if (c.last_fail == BRCM_JF_NOT_FOUND && !c.cur.targeted)
        printf("wlan: \"%.*s\" was not found with %s\n", (int)n->ssid_len, n->ssid,
               brcm_sec_name(c.cur.sec));
    if (c.last_fail == BRCM_JF_FW) {
        c.st = C_IDLE; /* nothing more to do with a dead firmware */
        c.rounds_done++;
        return;
    }
    brcm_disassoc();
    c.st = C_SETTLE;
    c.t = get_ticks();
    c.delay_ms = SETTLE_MS;
}

/*
 * Reconnecting, but the firmware has the link back by itself (its roam engine can take
 * longer than GRACE_MS): keep that link instead of tearing it down with the next round's
 * join. Only between joins (backoff pause, scan just ended): during a join attempt the link
 * events belong to that attempt.
 */
static bool recovered_by_firmware(const struct brcm_link *l)
{
    if (!c.reconnecting || !(l->link && l->keyed))
        return false;
    printf("wlan: link back without a new join (firmware roam)\n");
    c.reconnecting = false;
    c.failed_rounds = 0;
    c.st = C_CONNECTED;
    sample_quality();
    return true;
}

void brcm_conn_poll(void)
{
    if (!nnets)
        return;
    const struct brcm_link *l = brcm_link_state();
    switch (c.st) {
        case C_IDLE:
            return;
        case C_WAIT:
            if (recovered_by_firmware(l))
                return;
            if (ms_since(c.t) >= c.delay_ms)
                start_round();
            return;
        case C_SCANNING: {
            int s = brcm_escan_poll();
            if (s == BRCM_SCAN_RUNNING || recovered_by_firmware(l))
                return;
            plan_round();
            next_attempt();
            return;
        }
        case C_JOINING:
            joining();
            return;
        case C_SETTLE:
            if (ms_since(c.t) >= c.delay_ms)
                next_attempt();
            return;
        case C_CONNECTED:
            if (!(l->link && l->keyed)) {
                printf("wlan: link lost (reason %u); reconnecting unless the firmware gets it "
                       "back within %u s\n",
                       l->last_reason, GRACE_MS / 1000);
                c.q.valid = false;
                c.st = C_LOST;
                c.t = get_ticks();
                return;
            }
            if (ms_since(c.last_sample) >= SAMPLE_MS)
                sample_quality();
            if (ms_since(c.last_log) >= SIGNAL_LOG_MS)
                log_signal();
            return;
        case C_LOST:
            if (l->link && l->keyed) {
                printf("wlan: link back without a new join (firmware roam)\n");
                c.st = C_CONNECTED;
                sample_quality();
                return;
            }
            if (ms_since(c.t) >= GRACE_MS) {
                c.reconnecting = true;
                c.failed_rounds = 0;
                start_round();
            }
            return;
    }
}

int brcm_conn_start(void)
{
    if (!nnets) {
        printf("wlan: no saved network, not joining\n");
        return -1;
    }
    if (c.st == C_CONNECTED)
        return 0;
    c.st = C_WAIT;
    c.t = get_ticks();
    c.delay_ms = 0;
    c.failed_rounds = 0;
    printf("wlan: joining in the background (scan, then the strongest saved network)\n");
    return 0;
}

int brcm_conn_connect(u32 budget_ms)
{
    if (!nnets) {
        printf("wlan: no saved network, not joining\n");
        return -1;
    }
    if (c.st == C_CONNECTED)
        return 0;
    c.st = C_WAIT;
    c.t = get_ticks();
    c.delay_ms = 0;
    c.failed_rounds = 0;
    u32 rounds = c.rounds_done;
    u64 t0 = get_ticks();
    while (ms_since(t0) < budget_ms) {
        brcm_poll();
        brcm_conn_poll();
        if (c.st == C_CONNECTED)
            return 0;
        if (c.rounds_done != rounds)
            return -1; /* one full round without a connection; reconnects go on later */
        udelay(100);
    }
    printf("wlan: no connection within %u s; trying on in the background\n", budget_ms / 1000);
    return -1;
}
