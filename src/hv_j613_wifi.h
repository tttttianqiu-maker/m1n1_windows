/* SPDX-License-Identifier: MIT */

#ifndef HV_J613_WIFI_H
#define HV_J613_WIFI_H

#include "types.h"

/*
 * Built-in Wi-Fi for the J613 standalone launch (no Hackintosh): run_uefi.py's Wi-Fi block
 * (P_HV_WIFI stages 0, 1, 3 and the join) with the firmware and the saved networks read
 * from the stub ESP. Layout and formats: docs/J613-STANDALONE.md "Wi-Fi".
 *
 *   m1n1/wifi/firmware.cpio   brcm/<name> members (tools/j613/standalone_esp.py)
 *   m1n1/wifi/networks.bin    struct wlan_nets (wlan.h), only for wifi=on
 *
 * Every failure is logged and leaves Windows without Wi-Fi; none stops the launch.
 */

/* VALIDATE stage (NVMe up): reads the files for mode (enum hv_j613_wifi_mode) from ESP
 * number esp. */
void hv_j613_wifi_load(u32 mode, int esp);
/* READY stage, before hv_start: probe, firmware boot, background join; then discards. */
void hv_j613_wifi_start(void);
/* Frees what load read; the networks are wiped first. Safe to call more than once. */
void hv_j613_wifi_discard(void);

#endif
