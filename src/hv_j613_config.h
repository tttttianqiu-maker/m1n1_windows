/* SPDX-License-Identifier: MIT */

#ifndef HV_J613_CONFIG_H
#define HV_J613_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hv_j613_rtc.h"

/*
 * Standalone J613 switches, read from the stub ESP (m1n1/j613-standalone.conf)
 * instead of the Hackintosh's firmware/ folder that run_uefi.py reads.
 *
 *   # comment
 *   standalone=on      enter Windows without a host (default off)
 *   mtp=on|off         keyboard/trackpad bring-up; off = `j613 mtp off`
 *                      (also hides the AVHD device from Windows)
 *   trackpad=on|off    load the trackpad firmware from the ESP (default on)
 *   screen=on|off      mirror the guest framebuffer to the panel (default on;
 *                      without a host it is the only display)
 *   screen_rows=N      rows per mirror tick, 0 = m1n1 default
 *   battery=on|off     `j613 battery on` (default off)
 *   kbdlight=off|0..8  `j613 kbdlight on N` (default off)
 *   usb_reset=on|off   `j613 usb reset` (default off)
 *   usb_tunables=on|off  `j613 usb tunables`: + the ADT DRD tunables after the
 *                      ordered reset (default off; on implies usb_reset)
 *   clock=on|off|YYYY-MM-DD[THH:MM]  guest wall clock (`j613 clock`;
 *                      default on = the Air's RTC, hv_j613_rtc.h)
 *   tz=<POSIX TZ>      zone for clock=on, e.g. CET-1CEST,M3.5.0,M10.5.0/3
 *   utc_offset_minutes=N  fixed zone instead, minutes east of UTC; at most
 *                      one of tz= / utc_offset_minutes= (default UTC)
 *   wifi=off|probe|boot|on  built-in Wi-Fi (`j613 wifi ...`, default off): probe =
 *                      PCIe + chip only; boot = + firmware from the ESP and the
 *                      Windows adapter; on = + join a saved network
 *                      (hv_j613_wifi.c, docs/J613-STANDALONE.md)
 *   log=esp|off        write m1n1's log to m1n1/j613-standalone.log on this
 *                      ESP before Windows starts or before falling back to the
 *                      proxy (default esp; hv_j613_log.c)
 *
 * Unknown keys are counted and ignored (forward compatibility); a bad value
 * or a malformed line makes the whole file invalid, and an invalid file never
 * launches the guest.
 */

#define HV_J613_CONFIG_PATH     "m1n1/j613-standalone.conf"
#define HV_J613_CONFIG_MAX_SIZE 4096u
#define HV_J613_KBDLIGHT_OFF    UINT32_MAX

enum hv_j613_wifi_mode {
    HV_J613_WIFI_OFF,
    HV_J613_WIFI_PROBE,
    HV_J613_WIFI_BOOT,
    HV_J613_WIFI_ON,
};

struct hv_j613_config {
    bool standalone;
    bool mtp;
    bool trackpad;
    bool screen;
    uint32_t screen_rows;
    bool battery;
    uint32_t kbdlight; /* HV_J613_KBDLIGHT_OFF or 0..8 */
    bool usb_reset;
    bool usb_tunables;
    struct hv_j613_clock_setting clock;
    struct hv_j613_tz tz;
    uint32_t wifi; /* enum hv_j613_wifi_mode */
    bool log_esp;
    uint32_t unknown_keys;
    uint32_t error_line; /* 1-based line of the first error, 0 if none */
};

void hv_j613_config_defaults(struct hv_j613_config *config);
/* Parses text (not necessarily NUL-terminated). Returns false and sets
 * error_line on the first invalid line; *config then holds the defaults. */
bool hv_j613_config_parse(const char *text, size_t length, struct hv_j613_config *config);

#endif
