/* SPDX-License-Identifier: MIT */

#ifndef USB_HOTPLUG_H
#define USB_HOTPLUG_H

#ifdef USB_HOTPLUG_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64;
#ifndef BIT
#define BIT(x) (1U << (x))
#endif
#else
#include "types.h"
#endif

/*
 * J613 guest-port USB hot-plug (`j613 usb hotplug`): the pure part, host-tested in
 * tests/usb_hotplug_test.c. hv_usb_hotplug.c does the SPMI reads, logging and IRQ.
 *
 * Why: Linux drivers/usb/dwc3/dwc3-apple.c - the port's USB2 lines run through an eUSB2
 * repeater that the TPS6598x-family PD chip resets on every CC (dis)connect, so after
 * PHY + DWC3 init only one "device connected" event ever arrives; Linux tears PHY + DWC3
 * down and brings them up again on every cable event. Windows' inbox xHCI driver owns the
 * controller here, so m1n1 cannot redo that bring-up behind its back (the DWC3 reset wipes
 * every xHCI register and ring pointer Windows programmed). Instead m1n1 asks Windows to
 * reset the controller itself, the way xHCI 1.2 defines for that case (USBSTS.HCE, 5.4.2:
 * "an internal error condition ... which requires software to reset and reinitialize the
 * xHC"), and runs the Linux-ordered PHY + DWC3 sequence at that reset (hv_vgic.c HCRST
 * trap, usb_guest_reset_seq.c). Windows' usbxhci has such a reset-recovery path for
 * HCE/HSE (BUGCODE_USB3_DRIVER 0x144 live-dump subtypes 0x1001/0x1002, 0x1007/0x1008/0x100B).
 */

/* Linux drivers/usb/typec/tipd/tps6598x.h */
#define USBHP_TPS_STATUS_PLUG_PRESENT    BIT(0)
#define USBHP_TPS_STATUS_CONN_STATE_MASK (7U << 1)
#define USBHP_TPS_STATUS_PORTROLE        BIT(5)
#define USBHP_TPS_STATUS_DATAROLE        BIT(6)
#define USBHP_TPS_DATA_CONNECTION        BIT(0)
#define USBHP_TPS_DATA_USB2_CONNECTION   BIT(4)
#define USBHP_TPS_DATA_USB3_CONNECTION   BIT(5)

/* The part of the PD state whose change means "cable event" for the guest port. */
#define USBHP_KEY_PLUG      BIT(0)
#define USBHP_KEY_CONN_MASK (7U << 1)
#define USBHP_KEY_DFP       BIT(4)
#define USBHP_KEY_USB_DATA  BIT(5)
#define USBHP_KEY_CC_MASK   (USBHP_KEY_PLUG | USBHP_KEY_CONN_MASK)

/* Timing. Linux tipd polls every 500 ms without an IRQ (POLL_INTERVAL) and debounces cable
   events by 500 ms (CD321X_DEBOUNCE_DELAY_MS); we poll faster to see short unplugs. */
#define USBHP_POLL_MS     100
#define USBHP_DEBOUNCE_MS 500
#define USBHP_ESCALATE_MS 2000  /* HCE alone did not get a reset: add HSE */
#define USBHP_GIVEUP_MS   10000 /* no reset at all: take the error back, report */
#define USBHP_VERIFY_MS   5000  /* after the reset: wait this long for a port connect */
#define USBHP_MIN_GAP_MS  2000  /* between the end of one cycle and the next signal */

/* xHCI 1.2 5.4.2 USBSTS, 5.5.2.1 IMAN */
#define USBHP_XHCI_USBSTS_HCH   BIT(0)
#define USBHP_XHCI_USBSTS_HSE   BIT(2)
#define USBHP_XHCI_USBSTS_EINT  BIT(3)
#define USBHP_XHCI_USBSTS_HCE   BIT(12)
#define USBHP_XHCI_USBCMD_RS    BIT(0)
#define USBHP_XHCI_USBCMD_HCRST BIT(1)
#define USBHP_XHCI_IMAN_IP      BIT(0)
#define USBHP_XHCI_PORTSC_CCS   BIT(0)

u32 usbhp_key(u32 status, u32 data_status, bool data_known);

enum usbhp_event {
    USBHP_EV_NONE,
    USBHP_EV_INITIAL, /* first sample: the state Mu/boot left */
    USBHP_EV_ATTACH,
    USBHP_EV_DETACH,
    USBHP_EV_REPLUG, /* same end state, but the plug or CC went away in between */
    USBHP_EV_CHANGE, /* still plugged, data role / USB data connection changed */
    USBHP_EV_GLITCH, /* only non-CC bits flickered and came back: no resync */
};

struct usbhp_det {
    bool have;
    u32 stable, last;
    u64 last_change_ms;
    bool dirty, saw_unplug, saw_plug, saw_cc;
    u32 events;
};

enum usbhp_event usbhp_det_feed(struct usbhp_det *d, u32 key, u64 now_ms);
bool usbhp_event_needs_resync(enum usbhp_event ev);
const char *usbhp_event_name(enum usbhp_event ev);

enum usbhp_sig_state {
    USBHP_SIG_IDLE,
    USBHP_SIG_HCE,    /* USBSTS.HCE shown to the guest, IRQ sent */
    USBHP_SIG_HSE,    /* + USBSTS.HSE, IRQ sent again */
    USBHP_SIG_VERIFY, /* the guest reset the controller; watching the ports */
};

/* usbhp_sig_tick() result bits */
#define USBHP_ACT_START          BIT(0)
#define USBHP_ACT_INJECT         BIT(1)
#define USBHP_ACT_ESCALATE       BIT(2)
#define USBHP_ACT_GIVEUP         BIT(3)
#define USBHP_ACT_VERIFY_TIMEOUT BIT(4)
#define USBHP_ACT_WAIT_OS        BIT(5) /* an event waits for the OS to run the controller */

struct usbhp_sig {
    enum usbhp_sig_state st;
    enum usbhp_event ev; /* the event the current/pending cycle is for */
    bool pending;
    u64 t0;       /* HCE shown / reset seen */
    u64 last_end; /* end of the last cycle (0 = none yet) */
    bool virt_ip, virt_eint, virt_hse;
    u32 signals, resets, giveups;
};

void usbhp_sig_event(struct usbhp_sig *s, enum usbhp_event ev);
u32 usbhp_sig_tick(struct usbhp_sig *s, u64 now_ms, bool os_runs_controller);
/* The guest wrote USBCMD.HCRST. True when it answers our signal (cycle -> VERIFY). */
bool usbhp_sig_guest_hcrst(struct usbhp_sig *s, u64 now_ms);
/* VERIFY saw a port connect: the cycle is done. */
void usbhp_sig_verify_done(struct usbhp_sig *s, u64 now_ms);
bool usbhp_sig_signalling(const struct usbhp_sig *s);

/* What the guest reads/writes while a cycle is signalled. */
u32 usbhp_usbsts_view(const struct usbhp_sig *s, u32 hw);
u32 usbhp_iman_view(const struct usbhp_sig *s, u32 hw);
void usbhp_usbsts_written(struct usbhp_sig *s, u32 val);
void usbhp_iman_written(struct usbhp_sig *s, u32 val);

#endif
