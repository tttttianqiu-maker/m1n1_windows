/* SPDX-License-Identifier: MIT */
#ifndef HV_USBIO_H
#define HV_USBIO_H

#include "types.h"

/*
 * `j613 usbio ...` (P_HV_USBIO 0xc29), experimental, everything off by default.
 * Log prefixes "usbio:", "usb: diag:" and "bt:".
 *
 * op 0, set the mode bits:
 *   HV_USBIO_DIAG      read-only extra lines: the guest port's USB2 PHY state (SIG with its
 *                      HOSTDISCONNECT bit) before and after the ordered reset and at every
 *                      hot-plug cable event. Writes nothing.
 *   HV_USBIO_GBL_HOST  with `j613 usb tunables`: also the ADT's host-role DWC3 globals list
 *                      (tunable_DRD_USB31_GBL_HOST) right after the default one, as Aurora
 *                      Linux dwc3-apple.c orders them. A missing or malformed list is skipped.
 * op 1, Bluetooth probe now (needs the Wi-Fi probe of the same run): read-only decode of
 *   the BCM4388 Bluetooth PCIe function 01:00.1, its port's RID-to-SID table and the ADT
 *   /arm-io/bluetooth node. Writes only the function's own BAR registers to size them
 *   (decoding off, old values put back). Never boots, resets or maps the function.
 */
#define HV_USBIO_DIAG     BIT(0)
#define HV_USBIO_GBL_HOST BIT(1)
#define HV_USBIO_ALL      (HV_USBIO_DIAG | HV_USBIO_GBL_HOST)

#define HV_USBIO_OP_MODE     0
#define HV_USBIO_OP_BT_PROBE 1

extern u32 hv_usbio_mode;

/* 1 if taken, 0 for unknown bits (the mode stays as it was) */
int hv_usbio_set_mode(u32 mode);
/* 0 = the BCM4388 Bluetooth function was found and decoded */
int hv_usbio_bt_probe(void);

#endif
