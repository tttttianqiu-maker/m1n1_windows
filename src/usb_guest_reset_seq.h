/* SPDX-License-Identifier: MIT */

#ifndef USB_GUEST_RESET_SEQ_H
#define USB_GUEST_RESET_SEQ_H

#ifdef USB_GUEST_RESET_SEQ_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64;
#ifndef BIT
#define BIT(x) (1U << (x))
#endif
#else
#include "types.h"
#include "utils.h"
#endif

/*
 * The Linux-ordered guest-port teardown + bring-up (drivers/phy/apple/atc.c
 * atcphy_dwc3_reset_assert/_deassert, atcphy_usb2_power_off/_on; drivers/usb/dwc3/
 * dwc3-apple.c dwc3_apple_exit/_init) followed by Mu's DWC3 core init
 * (AppleUsbTypeCBringupDxe). Written against an I/O table so the host tests can
 * check the exact register order; usb.c runs it on the real MMIO.
 */

/* pipehandler (ADT usb-drd reg "unk3") */
#define USBRS_PH_AON_GEN                     0x1c
#define USBRS_PH_AON_GEN_DWC3_FORCE_CLAMP_EN BIT(4)
#define USBRS_PH_AON_GEN_DWC3_RESET_N        BIT(0)

/* ATC USB2 PHY (Linux atc.c USB2PHY_*) */
#define USBRS_U2_USBCTL           0x00
#define USBRS_U2_USBCTL_RUN       2
#define USBRS_U2_USBCTL_ISOLATION 4
#define USBRS_U2_CTL              0x04
#define USBRS_U2_CTL_RESET        BIT(0)
#define USBRS_U2_CTL_PORT_RESET   BIT(1)
#define USBRS_U2_CTL_APB_RESETN   BIT(2)
#define USBRS_U2_CTL_SIDDQ        BIT(3)
#define USBRS_U2_SIG              0x08
#define USBRS_U2_SIG_VBUS_FORCE   (BIT(0) | BIT(1) | BIT(2) | BIT(3))
#define USBRS_U2_SIG_HOST         (7U << 12)
/* read-only status: the eUSB2 PHY lost its repeater (Aurora Linux atc.c, GPL-2.0 OR
   BSD-2-Clause, 69fdc85: USB2PHY_SIG_HOSTDISCONNECT; it resets the PHY when this is set) */
#define USBRS_U2_SIG_HOSTDISCONNECT BIT(24)
#define USBRS_U2_MISCTUNE         0x1c
#define USBRS_U2_MISCTUNE_GATES   (BIT(29) | BIT(30))

/* T8122 ATC core block (Linux ATCPHY_EVT_USB2_CTL) */
#define USBRS_ATC_EVT_USB2_CTL          0x0
#define USBRS_ATC_EVT_USB2_CTL_EVT_EN   BIT(0)
#define USBRS_ATC_EVT_USB2_CTL_LOAD_CNT BIT(3)

/* DWC3 globals */
#define USBRS_DWC3_GSBUSCFG0          0xc100
#define USBRS_DWC3_GSBUSCFG1          0xc104
#define USBRS_DWC3_GCTL               0xc110
#define USBRS_DWC3_GCTL_CORESOFTRESET BIT(11)
#define USBRS_DWC3_GSNPSID            0xc120
#define USBRS_DWC3_GHWPARAMS1         0xc144
#define USBRS_DWC3_GUSB2PHYCFG        0xc200
#define USBRS_DWC3_GUSB3PIPECTL       0xc2c0
#define USBRS_DWC3_GFLADJ             0xc630
#define USBRS_DWC3_PHYSOFTRST         BIT(31)
#define USBRS_APPLE_CIO_LFPS          0xcd38
#define USBRS_APPLE_CIO_BW_NGT        0xcd3c
#define USBRS_APPLE_CIO_LINK_TIMER    0xcd40

struct usb_reset_io {
    u32 (*read32)(void *ctx, u64 addr);
    void (*write32)(void *ctx, u64 addr, u32 val);
    void (*udelay)(void *ctx, u32 us);
    /* optional: called right after the T8122 EVT_USB2_CTL write (log line) */
    void (*evt_done)(void *ctx, u32 before, u32 after);
    void *ctx;
};

struct usb_reset_regs {
    u64 ph;   /* pipehandler */
    u64 u2;   /* ATC USB2 PHY */
    u64 core; /* T8122 ATC core block, 0 when absent (T8103) */
    u64 dwc3; /* DWC3 core (the guest xHCI base) */
};

struct usb_reset_result {
    u32 snpsid; /* GSNPSID read after the DWC3 left reset */
};

/* 0 on success, -1 if the DWC3 did not answer with a known ID after release. */
int usb_guest_reset_seq(const struct usb_reset_io *io, const struct usb_reset_regs *r,
                        struct usb_reset_result *res);

/*
 * DWC3 controller tunables of the ADT (/arm-io/usb-drdN), which macOS applies after every
 * controller reset and which the core soft reset of usb_guest_reset_seq() undoes. Facts from
 * aurora-silicon/aura kboot_atc.c (drd_default_tunables: "without them a controller in device
 * mode enumerates but never finishes SET_CONFIGURATION ...; seen on T8132 J713 and T8122 J615")
 * and Aurora Linux dwc3-apple.c (block bases, applied after each core init); reimplemented here.
 * Each ADT entry is 12 bytes: offset:24 | size:8 (bits), mask, value; value |= (old & ~mask).
 * Offsets are relative to the block the list names, given from the DWC3 core base.
 */
#define USBRS_DRD_TUNABLE_COUNT 3
struct usb_drd_tunable_block {
    const char *adt_name;
    u32 base; /* from the DWC3 core base */
    u32 size;
};
extern const struct usb_drd_tunable_block usb_drd_tunable_blocks[USBRS_DRD_TUNABLE_COUNT];

/*
 * Validate one ADT tunable list against its block (all entries 32-bit, aligned, inside).
 * Returns the entry count, or -1 if the list is malformed.
 */
int usb_drd_tunables_check(const void *raw, u32 len, u32 block_size);
/* Apply a list usb_drd_tunables_check() accepted at dwc3 + block base. */
void usb_drd_tunables_apply(const struct usb_reset_io *io, u64 block_base, const void *raw,
                            u32 len);

/*
 * The host-role DWC3 globals list (`j613 usbio gblhost`). Aurora Linux dwc3-apple.c (GPL-2.0,
 * 69fdc85, facts only) applies "apple,tunable-gbl-host" to the globals block right after
 * "apple,tunable-gbl-default"; aura kboot_atc.c (MIT AND GPL-2.0-only, 416c096b, facts only)
 * fills that property from the ADT's tunable_DRD_USB31_GBL_HOST (same block: dwc3 + 0xc100,
 * 0x600). Whether the J613 ADT carries it is unknown (tools/j613/usbio.py lists it).
 */
extern const struct usb_drd_tunable_block usb_drd_gbl_host_block;

/*
 * All three checked default lists in dwc3-apple's order, with the checked host-role globals
 * list (host != NULL) right after the default globals: gbl-default, gbl-host, dbg, link.
 */
void usb_drd_tunables_apply_all(const struct usb_reset_io *io, u64 dwc3,
                                const void *const raw[USBRS_DRD_TUNABLE_COUNT],
                                const u32 len[USBRS_DRD_TUNABLE_COUNT], const void *host,
                                u32 host_len);

#endif
