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
 * The other assisted switches, all default off, same words as tools/j613/<name>.py
 * (lower case; an empty value is invalid here):
 *   cpu=off|fixed|auto          `j613 cpu` (hv_cpufreq.c), before cpufreq_init()
 *   m3=off|<name>[,<name>...]   `j613 m3` (M3_TUNE_*, chickens.c), before hv_init()
 *   usbio=off|diag,gblhost,bt   `j613 usbio` (hv_usbio.h); bt runs after the Wi-Fi start
 *   usb_hotplug=off|on|watch    `j613 usb hotplug` (hv_usb_hotplug.c); on implies usb_reset
 *   lid=off|on|poll             `j613 lid` (hv_lid.c)
 *   sensors=on|off              `j613 sensors` (hv_sensors.c)
 *   pmp=off|probe|start|on      `j613 pmp` (hv_pmp.c; on = start + CPU memory floor)
 *   display_notch=on|off        `j613 display notch`: a 16:10 guest below the notch
 *   display_probe=on|off        `j613 display probe`: read-only DCP/DART probe
 *   gpu_probe=on|off            `j613 gpu probe`: read-only GPU identity report (hv_gpu.c)
 *   poweroff=on|off             `j613 poweroff`: guest SYSTEM_OFF turns the Air off (hv_poweroff.c)
 *
 * Unknown keys are counted and ignored (forward compatibility); a bad value
 * or a malformed line makes the whole file invalid, and an invalid file never
 * launches the guest.
 */

#define HV_J613_CONFIG_PATH     "m1n1/j613-standalone.conf"
#define HV_J613_CONFIG_MAX_SIZE 4096u
#define HV_J613_KBDLIGHT_OFF    UINT32_MAX

/* Values as the m1n1 setters take them; hv_autonomous_runtime_j613.c checks them against
 * HV_CPUFREQ_*, HV_LID_*, PMP_MODE_*, HV_USB_HOTPLUG_*, HV_USBIO_* and M3_TUNE_*. */
enum hv_j613_cpu_mode { HV_J613_CPU_OFF, HV_J613_CPU_FIXED, HV_J613_CPU_AUTO };
enum hv_j613_lid_mode { HV_J613_LID_OFF, HV_J613_LID_ON, HV_J613_LID_POLL };
enum hv_j613_pmp_mode { HV_J613_PMP_OFF, HV_J613_PMP_PROBE, HV_J613_PMP_START, HV_J613_PMP_ON };
enum hv_j613_usb_hotplug_mode {
    HV_J613_USB_HOTPLUG_OFF,
    HV_J613_USB_HOTPLUG_ON,
    HV_J613_USB_HOTPLUG_WATCH,
};
#define HV_J613_USBIO_DIAG     1u /* HV_USBIO_DIAG */
#define HV_J613_USBIO_GBL_HOST 2u /* HV_USBIO_GBL_HOST */
#define HV_J613_M3_COUNT       8u /* M3_TUNE_COUNT */

/* tools/j613/m3tune.py BITS, in bit order (bit i = name i). */
extern const char *const hv_j613_m3_names[HV_J613_M3_COUNT];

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
    uint32_t cpu;         /* enum hv_j613_cpu_mode */
    uint32_t m3;          /* M3_TUNE_* mask */
    uint32_t usbio;       /* HV_J613_USBIO_* bits */
    bool usbio_bt;
    uint32_t usb_hotplug; /* enum hv_j613_usb_hotplug_mode */
    uint32_t lid;         /* enum hv_j613_lid_mode */
    bool sensors;
    uint32_t pmp; /* enum hv_j613_pmp_mode */
    bool display_notch;
    bool display_probe;
    bool gpu_probe;
    bool poweroff;
    uint32_t unknown_keys;
    uint32_t error_line; /* 1-based line of the first error, 0 if none */
};

void hv_j613_config_defaults(struct hv_j613_config *config);
/* Parses text (not necessarily NUL-terminated). Returns false and sets
 * error_line on the first invalid line; *config then holds the defaults. */
bool hv_j613_config_parse(const char *text, size_t length, struct hv_j613_config *config);

#endif
