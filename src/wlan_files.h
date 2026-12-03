/* SPDX-License-Identifier: MIT */

#ifndef WLAN_FILES_H
#define WLAN_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * J613 built-in Wi-Fi without the Hackintosh: what run_uefi.py and tools/j613/wifi_fw.py /
 * wifi_net.py do on the host before P_HV_WIFI, as pure functions (no hardware, host-tested
 * against the Python with shared fixtures: tests/test_j613_standalone_wifi.py).
 *
 * Firmware: the host tool (tools/j613/standalone_esp.py) packs the files asahi-installer
 * would install (wifi_fw.Collection.files(): brcmfmac<chip><stepping>-pcie.apple,<board>
 * [-<module>[-<vendor>[-<version>]]][-<antenna>].<kind>) as a newc cpio, NVRAM text already
 * processed. wlan_fw_select() is wifi_fw.select() on that cpio: the brcmfmac lookup order
 * (pcie.c brcmf_pcie_prepare_fw_request) over the stepping names of the chip revision.
 */

enum wlan_fw_kind {
    WLAN_FW_BIN,   /* firmware (.trx) */
    WLAN_FW_TXT,   /* NVRAM text */
    WLAN_FW_CLM,   /* .clm_blob */
    WLAN_FW_TXCAP, /* .txcap_blob */
    WLAN_FW_SIG,   /* .sig */
    WLAN_FW_KINDS,
};
extern const char *const wlan_fw_kind_ext[WLAN_FW_KINDS];

#define WLAN_FW_BOARD_J613  "apple,dnieper" /* wifi_fw.BOARD_J613 */
#define WLAN_FW_MAX_BASES   2
#define WLAN_FW_BASE_LEN    16
#define WLAN_FW_MAX_BOARDS  6
#define WLAN_FW_BOARD_LEN   128
#define WLAN_FW_NAME_LEN    192

/* What the probe found (wlan_info) plus the ADT antenna: the inputs of wifi_fw.select(). */
struct wlan_fw_ident {
    uint16_t chip;
    uint8_t chiprev;
    const char *board;
    bool otp_valid;
    char module[17], vendor[17], version[17]; /* Apple OTP strings */
    char antenna[9];                          /* "" = unknown */
};

struct wlan_fw_choice {
    char base[WLAN_FW_BASE_LEN]; /* "4388c0" */
    const void *data[WLAN_FW_KINDS];
    size_t size[WLAN_FW_KINDS];
    char name[WLAN_FW_KINDS][WLAN_FW_NAME_LEN]; /* "" = not found */
    bool without_nvram; /* only a firmware without NVRAM was found (wifi_fw: "using ...
                           without NVRAM") */
};

/* wifi_fw.stepping_base() then linux_fw_base(), duplicates dropped. Returns the count. */
size_t wlan_fw_bases(uint16_t chip, uint8_t chiprev, char out[WLAN_FW_MAX_BASES][WLAN_FW_BASE_LEN]);
/* wifi_fw.board_types(). Returns the count. */
size_t wlan_fw_board_types(const struct wlan_fw_ident *id,
                           char out[WLAN_FW_MAX_BOARDS][WLAN_FW_BOARD_LEN]);
/* wifi_fw.select(): true when a firmware (.bin) was found. */
bool wlan_fw_select(const void *cpio, size_t size, const struct wlan_fw_ident *id,
                    struct wlan_fw_choice *out);

/* wifi_fw.antenna_from_adt(): /arm-io/wlan wifi-antenna-sku-info bytes 8..15. */
void wlan_fw_antenna_from_sku(const void *raw, size_t len, char out[9]);

/* wifi_fw.nvram_blob() (brcmfmac brcmf_fw_nvram_strip, one device). mac: 6 bytes or NULL.
 * 0 = *out_len bytes written; -1 empty NVRAM, -2 multi-device NVRAM, -3 out too small. */
#define WLAN_NVRAM_MAX      64000 /* BRCMF_FW_MAX_NVRAM_SIZE */
#define WLAN_NVRAM_BLOB_MAX (WLAN_NVRAM_MAX + 64)
int wlan_nvram_blob(const char *text, size_t len, const uint8_t *mac, uint8_t *out, size_t cap,
                    size_t *out_len);

/* The 256-byte random seed Apple's firmware wants below the NVRAM (brcmfmac
 * brcmf_pcie_add_random_seed; run_uefi.py: os.urandom(256)): SHA-256 in counter mode over
 * the SEP's random bytes, iBoot's /chosen random-seed and a counter value. */
#define WLAN_SEED_SIZE 256
void wlan_seed_derive(const void *sep, size_t sep_len, const void *adt, size_t adt_len,
                      uint64_t salt, uint8_t out[WLAN_SEED_SIZE]);

/* m1n1/wifi/networks.bin = struct wlan_nets (wlan.h, tools/j613/wifi_net.py
 * pack_wlan_nets): little-endian, exactly this size. Returns how many of its networks
 * wlan_set_networks() takes (>= 0), or -1 wrong size, -2 wrong magic, -3 count > 8.
 * Reads lengths only; never copies or prints a key. */
#define WLAN_NETS_FILE_SIZE (8 + 8 * 140)
int wlan_nets_file_check(const void *buf, size_t size);

#endif
