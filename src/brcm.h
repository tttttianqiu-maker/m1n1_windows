/* SPDX-License-Identifier: ISC */
#ifndef BRCM_H
#define BRCM_H

#ifdef BRCM_HOST_TEST
#include "brcm_host_test.h" /* tests/c: host build of the protocol code */
#else
#include "types.h"
#endif

/*
 * Broadcom FullMAC chip over PCIe (BCM4388 on J613), the parts of Linux brcmfmac m1n1 needs:
 * backplane/core handling, OTP, firmware download, shared-memory handshake, console.
 */

struct wlan_pci;

/* One firmware set, handed over by the host (run_uefi.py) for P_HV_WIFI stage 1. */
struct brcm_fw_set {
    u64 fw, fw_len;       /* brcmfmac<chip><rev>-pcie.apple,<board>.bin (macOS .trx) */
    u64 nvram, nvram_len; /* processed NVRAM blob (host does brcmfmac's text -> binary) */
    u64 clm, clm_len;     /* .clm_blob (macOS .clmb), optional */
    u64 txcap, txcap_len; /* .txcap_blob (macOS .txcb), optional */
    u64 sig, sig_len;     /* .sig, optional */
    u64 seed;             /* 256 random bytes from the host (Apple firmware wants a seed) */
    u64 cal, cal_len;     /* ADT /arm-io/wlan wifi-calibration-msf ("calload"), optional */
    u64 mac;              /* ADT /chosen mac-address-wifi0 in the low 6 bytes, or 0 */
};
_Static_assert(sizeof(struct brcm_fw_set) == 14 * 8, "tools/j613/wifi_net.py FW_SET_FIELDS");

struct brcm_otp {
    char module[16], vendor[16], version[16];
    bool valid;
};

int brcm_attach(const struct wlan_pci *pci);
const struct brcm_otp *brcm_otp(void);
void brcm_raminfo(u32 *rambase, u32 *ramsize);
int brcm_boot(const struct brcm_fw_set *fw);
void brcm_console_poll(void);

/* brcm_fwil.c: after brcm_boot + brcm_msgbuf_init */
extern u8 brcm_mac[6]; /* the dongle's MAC once brcm_dongle_init ran */
int brcm_dongle_init(const struct brcm_fw_set *fw);
/* blocking WPA2-PSK join by SSID (PMK, then the passphrase); 0 = associated and keyed */
int brcm_join(const u8 *ssid, u32 ssid_len, const u8 *pmk, const char *pass, u32 pass_len);
int brcm_iovar_get(const char *name, void *data, u32 len);
int brcm_iovar_set(const char *name, const void *data, u32 len);
int brcm_iovar_int_get(const char *name, u32 *val);
int brcm_iovar_int_set(const char *name, u32 val);

/* what the firmware can do (feature.c: "cap" string, "mfp", "sup_wpa", "scan_ver") */
struct brcm_caps {
    bool sae;      /* "sae" in the capability string: WPA3-Personal with the firmware's SAE */
    bool sae_ext;  /* "sae_ext" */
    bool mfp;      /* management frame protection (802.11w), needed by SAE */
    bool fwsup;    /* firmware supplicant (sup_wpa) */
    u16 scan_ver;  /* escan parameter layout: 1 (no "scan_ver"), 2, 3 or 4 */
};
const struct brcm_caps *brcm_caps(void);

/* one join attempt (cfg80211.c brcmf_cfg80211_connect with the firmware supplicant) */
enum brcm_sec {
    BRCM_SEC_PSK,            /* WPA2-PSK, the host-derived PMK */
    BRCM_SEC_PSK_PASSPHRASE, /* WPA2-PSK, the firmware derives the PMK from the passphrase */
    BRCM_SEC_SAE,            /* WPA3-Personal: SAE offload + 4-way handshake in the firmware */
};
struct brcm_join_req {
    const u8 *ssid;
    u32 ssid_len;
    const u8 *pmk; /* 32 bytes (PSK) */
    const char *pass;
    u32 pass_len;  /* PSK_PASSPHRASE, SAE */
    enum brcm_sec sec;
    u8 mfp;        /* 0 none, 1 capable, 2 required (from the AP's RSN capabilities) */
    bool group_tkip; /* the AP's group cipher is TKIP (mixed WPA/WPA2 networks) */
    const u8 *bssid; /* NULL: any BSS of that SSID */
    u16 chanspec;    /* 0: every channel */
};
enum { BRCM_JOIN_PENDING, BRCM_JOIN_OK, BRCM_JOIN_FAILED };
enum brcm_join_fail {
    BRCM_JF_NONE,
    BRCM_JF_SETUP,     /* security iovars, PMK or the join request were refused */
    BRCM_JF_NOT_FOUND, /* no such network (or not with this security) */
    BRCM_JF_AUTH,      /* 802.11/SAE authentication refused (SAE: wrong password?) */
    BRCM_JF_ASSOC,     /* association refused */
    BRCM_JF_HANDSHAKE, /* 4-way handshake timeout (wrong password?) */
    BRCM_JF_TIMEOUT,
    BRCM_JF_FW,        /* firmware halted */
};
/* security settings + "join"; 0 = request accepted, the outcome comes from brcm_join_poll */
int brcm_join_start(const struct brcm_join_req *r, u32 timeout_ms);
int brcm_join_poll(void);
enum brcm_join_fail brcm_join_failure(void);
const char *brcm_join_failure_str(enum brcm_join_fail f, enum brcm_sec sec);
void brcm_disassoc(void);
const char *brcm_sec_name(enum brcm_sec sec);
/* "wlan: CONNECTED to <bssid>, RSSI .. dBm, ..." */
void brcm_log_connected(const u8 *ssid, u32 ssid_len, enum brcm_sec sec);

/* escan (cfg80211.c brcmf_run_escan / brcmf_cfg80211_escan_handler) */
#define BRCM_AKM_PSK        BIT(0) /* 00-0f-ac:2 */
#define BRCM_AKM_SAE        BIT(1) /* 00-0f-ac:8 */
#define BRCM_AKM_PSK_SHA256 BIT(2) /* 00-0f-ac:6 */
#define BRCM_AKM_FT_PSK     BIT(3) /* 00-0f-ac:4 */
#define BRCM_AKM_FT_SAE     BIT(4) /* 00-0f-ac:9 */
#define BRCM_AKM_8021X      BIT(5) /* 00-0f-ac:1/3/5/... enterprise */
#define BRCM_AKM_OTHER      BIT(6) /* OWE, SAE-EXT, DPP, ... */
struct brcm_bss {
    u8 bssid[6];
    u8 ssid_len; /* 0: hidden (empty or zeroed SSID in the beacon) */
    u8 ssid[32];
    s16 rssi;
    u16 chanspec;
    u8 akm;          /* BRCM_AKM_* from the RSN element */
    bool rsn, wpa1, privacy, ccmp, group_tkip, mfpc, mfpr;
};
#define BRCM_SCAN_MAX 48
enum { BRCM_SCAN_IDLE, BRCM_SCAN_RUNNING, BRCM_SCAN_DONE, BRCM_SCAN_FAILED };
/* active scan of every channel; the SSIDs (hidden networks) get directed probe requests */
int brcm_escan_start(const u8 (*ssids)[32], const u8 *ssid_lens, u32 n);
/* BRCM_SCAN_*; a scan without a completion event ends as DONE after 12 s */
int brcm_escan_poll(void);
const struct brcm_bss *brcm_escan_results(u32 *n);
struct brcm_event;
void brcm_escan_event(const struct brcm_event *ev); /* E_ESCAN_RESULT, from brcm_msgbuf.c */
/* "36 (5 GHz, DFS)" */
void brcm_chanspec_str(u16 chanspec, char *buf, u32 len);

/* link quality of the current association */
int brcm_get_rssi(s32 *dbm);
int brcm_get_rate(u32 *kbps);
int brcm_get_chanspec(u16 *chanspec);

/* brcm_conn.c: saved networks, scan + join of the strongest, reconnect with backoff */
struct brcm_net {
    u8 ssid[32];
    u32 ssid_len;
    u8 pmk[32];
    char pass[64];
    u32 pass_len; /* 0: only the PMK is known (64 hex digits were given): no SAE */
};
#define BRCM_MAX_NETS 8
/* copies the list (keys stay in m1n1's memory for reconnects); the old copy is wiped */
void brcm_conn_set_networks(const struct brcm_net *nets, u32 count);
/* blocking: one scan + join round, at most budget_ms; 0 = connected. Reconnects go on in
   brcm_conn_poll either way. */
int brcm_conn_connect(u32 budget_ms);
/* non-blocking: the first scan + join round starts from the next brcm_conn_poll (standalone
   boot, where Windows should not wait for the join); 0 = started or already connected */
int brcm_conn_start(void);
/* from wlan_poll after brcm_poll: link watch, reconnect with backoff, signal sampling */
void brcm_conn_poll(void);
struct brcm_quality {
    bool valid;   /* connected and sampled */
    s32 rssi;     /* dBm */
    u32 rate_kbps;
    u16 chanspec;
    u32 reconnects;
};
const struct brcm_quality *brcm_conn_quality(void);

#endif
