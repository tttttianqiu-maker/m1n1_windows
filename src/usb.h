/* SPDX-License-Identifier: MIT */

#ifndef USB_H
#define USB_H

#include "iodev.h"
#include "types.h"
#include "usb_dwc3.h"

dwc3_dev_t *usb_bringup(u32 idx);

void usb_init(void);
void usb_hpm_restore_irqs(bool force);
void usb_guest_port_power_up(void);
void usb_guest_port_print_status(void);
void usb_guest_port_phy_print(const char *tag);
void usb_guest_port_phy_refresh(void);
void usb_guest_port_phy_host_mode(void);
int usb_guest_port_reset_ordered(u64 dwc3);
/* `j613 usb tunables`: ADT DRD tunables after the ordered reset (usb_guest_reset_seq.h) */
extern bool hv_usb_drd_tunables;
/* `j613 usbio diag`: one read-only line of the guest port's USB2 PHY state */
void usb_guest_port_u2_diag(const char *tag);

/* Read-only TPS6598x-family sample of the guest port (hpm1), for the hot-plug watch. */
struct usb_hpm_sample {
    u32 status;      /* STATUS 0x1a */
    u32 data_status; /* DATA_STATUS 0x5f */
    u64 int_event;   /* INT_EVENT1 0x14 (logged only, never cleared) */
    bool ok, data_ok, event_ok;
};
#define USB_HPM_DATA  1 /* also read DATA_STATUS */
#define USB_HPM_EVENT 2 /* also read INT_EVENT1 */
int usb_guest_port_hpm_sample(struct usb_hpm_sample *s, u32 what);
void usb_iodev_init(void);
void usb_iodev_shutdown(void);
void usb_iodev_vuart_setup(iodev_id_t iodev);

#endif
