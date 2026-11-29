/* SPDX-License-Identifier: MIT */
#ifndef HV_USB_HOTPLUG_H
#define HV_USB_HOTPLUG_H

#include "types.h"

/*
 * J613 guest-port USB hot-plug (`j613 usb hotplug`, off by default). Log prefix "usbhp:".
 * mode 0 = off, 1 = on (watch the PD chip, ask Windows for a controller reset on a cable
 * event; implies the ordered reset of `j613 usb reset`), 2 = watch only (log cable events,
 * never touch the guest's view).
 */
#define HV_USB_HOTPLUG_OFF   0
#define HV_USB_HOTPLUG_ON    1
#define HV_USB_HOTPLUG_WATCH 2

int hv_usb_hotplug_set_mode(u32 mode);
bool hv_usb_hotplug_active(void); /* mode ON */
void hv_usb_hotplug_poll(void);

/* xHCI trap (hv_vgic.c): guest reads/writes of USBSTS and IMAN0, and its HCRST. */
u32 hv_usb_hotplug_usbsts_read(u32 hw);
u32 hv_usb_hotplug_iman_read(u32 hw);
void hv_usb_hotplug_usbsts_write(u32 val);
void hv_usb_hotplug_iman_write(u32 val);
void hv_usb_hotplug_guest_hcrst(void);

/* hv_vgic.c: does the OS (not Mu) run the guest xHCI, and its port registers. */
bool hv_j313_xhci_os_owns(void);
bool hv_j313_xhci_port_status(u32 *p1, u32 *p2);

#endif
