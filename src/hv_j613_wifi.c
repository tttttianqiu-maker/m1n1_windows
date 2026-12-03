/* SPDX-License-Identifier: MIT */

/*
 * J613 standalone Wi-Fi: the run_uefi.py Wi-Fi block, with the host's inputs taken from the
 * stub ESP and the Air itself (hv_j613_wifi.h):
 *
 *   run_uefi.py                               here
 *   P_HV_WIFI 0 (probe, wlan_info)            wlan_probe()
 *   wifi_fw.select(firmware/wifi, ...)        wlan_fw_select() on m1n1/wifi/firmware.cpio
 *   wifi_fw.nvram_blob(), mac_from_adt()      wlan_nvram_blob(), /chosen mac-address-wifi0
 *   antenna_from_adt(), calblob_from_adt()    the same ADT properties
 *   os.urandom(256) seed                      wlan_seed_derive() over SEP + iBoot entropy
 *   P_HV_WIFI 1 (brcm_fw_set)                 wlan_boot()
 *   wifi_net.pack_wlan_nets(firmware/wifi-net) m1n1/wifi/networks.bin (the same bytes)
 *   P_HV_WIFI 3, 4 (blocking join, ~2 min)    wlan_set_networks(), wlan_connect_start():
 *                                             the join runs from wlan_poll while Windows
 *                                             boots, instead of delaying the boot
 *
 * No password or key is ever printed (wlan.c/brcm_conn.c print network names only). The
 * networks file is wiped from m1n1's heap once wlan.c holds its copy.
 */

#include "hv_j613_wifi.h"

#include "adt.h"
#include "brcm.h"
#include "hv_j613_config.h"
#include "iodev.h"
#include "malloc.h"
#include "sep.h"
#include "string.h"
#include "utils.h"
#include "wlan.h"
#include "wlan_files.h"

int rust_esp_read_file(const char *path, size_t max, int *esp, void **data, size_t *size);

#define WIFI_CPIO_PATH     "m1n1/wifi/firmware.cpio"
#define WIFI_NETS_PATH     "m1n1/wifi/networks.bin"
#define WIFI_CPIO_MAX      (64u * 1024u * 1024u)
#define SEP_SEED_BYTES     64

_Static_assert(sizeof(struct wlan_nets) == WLAN_NETS_FILE_SIZE, "networks.bin layout");

#define WIFI_LOG(...)                                                                              \
    do {                                                                                           \
        printf("Standalone J613: Wi-Fi: " __VA_ARGS__);                                            \
        iodev_console_kick();                                                                      \
    } while (0)

static struct {
    u32 mode;
    void *cpio;
    size_t cpio_size;
    void *nets;
    size_t nets_size;
} w;

static const char *const mode_names[] = {
    [HV_J613_WIFI_OFF] = "off",
    [HV_J613_WIFI_PROBE] = "probe",
    [HV_J613_WIFI_BOOT] = "boot",
    [HV_J613_WIFI_ON] = "on",
};

static void wipe(void *p, size_t n)
{
    volatile u8 *v = p;
    while (n--)
        *v++ = 0;
}

void hv_j613_wifi_discard(void)
{
    if (w.nets) {
        wipe(w.nets, w.nets_size);
        free(w.nets);
    }
    free(w.cpio);
    memset(&w, 0, sizeof(w));
}

void hv_j613_wifi_load(u32 mode, int esp)
{
    int e, ret;

    hv_j613_wifi_discard();
    if (mode > HV_J613_WIFI_ON)
        mode = HV_J613_WIFI_OFF;
    w.mode = mode;
    if (mode < HV_J613_WIFI_BOOT)
        return;

    e = esp;
    ret = rust_esp_read_file(WIFI_CPIO_PATH, WIFI_CPIO_MAX, &e, &w.cpio, &w.cpio_size);
    if (ret || !w.cpio) {
        w.cpio = NULL;
        w.cpio_size = 0;
        if (ret == -2 || !ret)
            WIFI_LOG("wifi=%s, but no %s on ESP %d (`j613 standalone-esp-files`)\n",
                     mode_names[mode], WIFI_CPIO_PATH, esp);
        else
            WIFI_LOG("wifi=%s, but %s is unreadable (error %d%s)\n", mode_names[mode],
                     WIFI_CPIO_PATH, ret, ret == -3 ? ": larger than 64 MiB" : "");
    } else {
        WIFI_LOG("wifi=%s, firmware from %s (%lu bytes)\n", mode_names[mode], WIFI_CPIO_PATH,
                 (u64)w.cpio_size);
    }

    if (mode != HV_J613_WIFI_ON)
        return;
    e = esp;
    ret = rust_esp_read_file(WIFI_NETS_PATH, WLAN_NETS_FILE_SIZE, &e, &w.nets, &w.nets_size);
    if (ret) {
        w.nets = NULL;
        w.nets_size = 0;
        if (ret == -2)
            WIFI_LOG("no %s: no network to join\n", WIFI_NETS_PATH);
        else
            WIFI_LOG("cannot read %s (error %d%s)\n", WIFI_NETS_PATH, ret,
                     ret == -3 ? ": larger than a network list" : "");
    }
}

static void copy_otp(char *dst, const char *src)
{
    size_t n = 0;
    while (n < 16 && src[n]) {
        dst[n] = src[n];
        n++;
    }
    dst[n] = '\0';
}

static const void *adt_prop(const char *path, const char *name, u32 *len)
{
    int node = adt_path_offset(adt, path);
    const void *p = node < 0 ? NULL : adt_getprop(adt, node, name, len);
    if (!p)
        *len = 0;
    return p;
}

static bool make_seed(u8 seed[WLAN_SEED_SIZE])
{
    u8 sep[SEP_SEED_BYTES];
    size_t sep_len = sep_get_random(sep, sizeof(sep));
    u32 adt_len;
    const void *adt_seed = adt_prop("/chosen", "random-seed", &adt_len);

    if (sep_len + adt_len < 32) {
        WIFI_LOG("no random source (SEP %lu bytes, ADT random-seed %u bytes): firmware not "
                 "started\n",
                 (u64)sep_len, adt_len);
        wipe(sep, sizeof(sep));
        return false;
    }
    wlan_seed_derive(sep, sep_len, adt_seed, adt_len, get_ticks(), seed);
    wipe(sep, sizeof(sep));
    WIFI_LOG("firmware random seed from %lu SEP bytes and %u ADT random-seed bytes\n",
             (u64)sep_len, adt_len);
    return true;
}

static bool boot_firmware(const struct wlan_info *info)
{
    static struct wlan_fw_choice ch;
    struct wlan_fw_ident id = {
        .chip = info->chip,
        .chiprev = info->chiprev,
        .board = WLAN_FW_BOARD_J613,
        .otp_valid = info->otp_valid,
    };
    u8 mac[6] = {0}, seed[WLAN_SEED_SIZE];
    bool have_mac = false;
    u8 *nvram = NULL;
    size_t nvram_len = 0;
    u32 len;
    const u8 *p;

    if (!w.cpio) {
        WIFI_LOG("no firmware: Windows gets no Wi-Fi adapter\n");
        return false;
    }
    copy_otp(id.module, info->module);
    copy_otp(id.vendor, info->vendor);
    copy_otp(id.version, info->version);
    p = adt_prop("/arm-io/wlan", "wifi-antenna-sku-info", &len);
    wlan_fw_antenna_from_sku(p, len, id.antenna);
    p = adt_prop("/chosen", "mac-address-wifi0", &len);
    if (p && len >= 6) {
        memcpy(mac, p, 6);
        have_mac = mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5];
    }
    const void *cal = adt_prop("/arm-io/wlan", "wifi-calibration-msf", &len);
    u32 cal_len = cal ? len : 0;
    WIFI_LOG("antenna %s, MAC %s, calibration %u bytes\n", id.antenna[0] ? id.antenna : "none",
             have_mac ? "from the ADT" : "none", cal_len);

    if (!wlan_fw_select(w.cpio, w.cpio_size, &id, &ch)) {
        WIFI_LOG("no firmware for chip %x rev %u, board %s in %s: Windows gets no Wi-Fi "
                 "adapter\n",
                 id.chip, id.chiprev, id.board, WIFI_CPIO_PATH);
        return false;
    }
    for (int k = 0; k < WLAN_FW_KINDS; k++)
        if (ch.name[k][0])
            WIFI_LOG("%s: %s (%lu bytes)\n", wlan_fw_kind_ext[k], ch.name[k], (u64)ch.size[k]);
    if (ch.without_nvram)
        WIFI_LOG("using %s without NVRAM: the firmware will lack its board calibration\n",
                 ch.base);

    if (ch.data[WLAN_FW_TXT]) {
        nvram = malloc(WLAN_NVRAM_BLOB_MAX);
        int r = nvram ? wlan_nvram_blob(ch.data[WLAN_FW_TXT], ch.size[WLAN_FW_TXT],
                                        have_mac ? mac : NULL, nvram, WLAN_NVRAM_BLOB_MAX,
                                        &nvram_len)
                      : -3;
        if (r) {
            WIFI_LOG("NVRAM %s unusable (%s)\n", ch.name[WLAN_FW_TXT],
                     r == -1 ? "empty" : r == -2 ? "multi-device" : "no memory");
            free(nvram);
            return false;
        }
    }
    if (!make_seed(seed)) {
        free(nvram);
        return false;
    }

    struct brcm_fw_set set = {
        .fw = (u64)ch.data[WLAN_FW_BIN],
        .fw_len = ch.size[WLAN_FW_BIN],
        .nvram = (u64)nvram,
        .nvram_len = nvram_len,
        .clm = (u64)ch.data[WLAN_FW_CLM],
        .clm_len = ch.size[WLAN_FW_CLM],
        .txcap = (u64)ch.data[WLAN_FW_TXCAP],
        .txcap_len = ch.size[WLAN_FW_TXCAP],
        .sig = (u64)ch.data[WLAN_FW_SIG],
        .sig_len = ch.size[WLAN_FW_SIG],
        .seed = (u64)seed,
        .cal = (u64)cal,
        .cal_len = cal_len,
        .mac = 0,
    };
    if (have_mac)
        memcpy(&set.mac, mac, 6);

    int ret = wlan_boot(&set);
    wipe(seed, sizeof(seed));
    free(nvram);
    WIFI_LOG("firmware boot + dongle init %s (fw %lu bytes, NVRAM %lu, CLM %lu, txcap %lu, "
             "signature %lu, calibration %u)\n",
             ret == 0 ? "OK" : "FAILED", (u64)set.fw_len, (u64)nvram_len, (u64)set.clm_len,
             (u64)set.txcap_len, (u64)set.sig_len, cal_len);
    return ret == 0;
}

static void join(void)
{
    int n;

    if (!w.nets) {
        WIFI_LOG("Windows gets the adapter; no saved network to join\n");
        return;
    }
    n = wlan_nets_file_check(w.nets, w.nets_size);
    if (n < 0) {
        WIFI_LOG("%s is not a network list (error %d; make it with "
                 "tools/j613/standalone_esp.py)\n",
                 WIFI_NETS_PATH, n);
        return;
    }
    if (n == 0) {
        WIFI_LOG("%s holds no usable network\n", WIFI_NETS_PATH);
        return;
    }
    if (wlan_set_networks((const struct wlan_nets *)w.nets) || wlan_connect_start()) {
        WIFI_LOG("join not started\n");
        return;
    }
    WIFI_LOG("joining the strongest of %d saved network(s) while Windows starts\n", n);
}

void hv_j613_wifi_start(void)
{
    struct wlan_info info;

    if (w.mode == HV_J613_WIFI_OFF) {
        WIFI_LOG("off (wifi=off)\n");
        return;
    }
    int ret = wlan_probe(&info);
    if (info.otp_valid)
        WIFI_LOG("probe %s: chip %x rev %u, OTP module=%.16s vendor=%.16s version=%.16s\n",
                 ret ? "FAILED" : "OK", info.chip, info.chiprev, info.module, info.vendor,
                 info.version);
    else
        WIFI_LOG("probe %s: chip %x rev %u, no OTP\n", ret ? "FAILED" : "OK", info.chip,
                 info.chiprev);
    if (ret || w.mode == HV_J613_WIFI_PROBE || !info.attached)
        goto out;
    if (!boot_firmware(&info))
        goto out;
    if (w.mode == HV_J613_WIFI_BOOT) {
        WIFI_LOG("wifi=boot: Windows gets the adapter, no join\n");
        goto out;
    }
    join();
out:
    hv_j613_wifi_discard();
}
