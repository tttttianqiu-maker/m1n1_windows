/* SPDX-License-Identifier: MIT */
#ifndef BT_PCI_PROBE_H
#define BT_PCI_PROBE_H

/*
 * Read-only decode of the BCM4388 Bluetooth PCIe function (01:00.1 behind the Wi-Fi
 * function's link) for `j613 usbio bt`. Pure: it reaches config space only through an
 * I/O table, so the host test can feed it a fake function. bt_pci.c runs it on the ECAM.
 *
 * Facts (no code taken): Aurora Linux t8122-jxxx.dtsi (GPL-2.0+ OR MIT, 69fdc85):
 * bluetooth@0,1 = "pci14e4,5f72" on port00; drivers/bluetooth/hci_bcm4377.c (GPL-2.0-only OR
 * MIT, 69fdc85): BCM4388_DEVICE_ID 0x5f72, config windows at 0x70/0x74/0x78/0x80/0x84 and
 * the subsystem control word at 0x88; Glass drivers/AppleBcmBluetooth (MIT, ba7ea4b):
 * a physical BCM4388 has a 64-bit BAR0 (64 KiB) and a 64-bit BAR2 (16 MiB).
 */

#ifdef BT_PCI_PROBE_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#else
#include "types.h"
#endif

#define BT_PCI_VENDOR_BROADCOM 0x14e4
#define BT_PCI_DEVICE_BCM4388  0x5f72

/* config-space dwords hci_bcm4377 programs before it touches a BAR (read here, never written) */
#define BT_PCI_NWIN 6
extern const u16 bt_pci_win_offsets[BT_PCI_NWIN];

#define BT_PCI_MAX_EXT 16

struct bt_cfg_io {
    u32 (*read32)(void *ctx, u32 off);  /* off: dword aligned, < 0x1000 */
    void (*write32)(void *ctx, u32 off, u32 val);
    void *ctx;
};

struct bt_pci_info {
    u16 vendor, device;
    u32 class_rev;  /* class << 8 | revision */
    u8 header_type;
    u16 command, status;
    u32 bar[6];     /* raw BAR registers */
    bool bars_sized; /* sizing ran (memory decoding was off) */
    u64 bar0_size, bar2_size; /* 64-bit memory BAR pairs at 0 and 2; 0 = not such a BAR */
    u8 pm_cap, msi_cap, msix_cap, pcie_cap; /* capability offsets, 0 = absent */
    u16 pmcsr, msi_ctrl, devctl, lnksta;
    u8 n_ext;
    u16 ext_id[BT_PCI_MAX_EXT]; /* extended capability IDs in list order */
    bool caps_bad; /* a capability pointer was out of range or the list looped */
    u32 win[BT_PCI_NWIN];
};

/* Results of bt_pci_probe() */
#define BT_PCI_OK         0  /* 14e4:5f72, decoded */
#define BT_PCI_ABSENT     -1 /* no function there (all ones) */
#define BT_PCI_OTHER      -2 /* a function, but not the BCM4388 Bluetooth one: IDs only */
#define BT_PCI_BAD_CAPS   -3 /* decoded, but the capability list is malformed */

/*
 * Decode the function. Writes config space only to size BAR0/BAR2 (all-ones, then the
 * old value back), and only while memory decoding is off (PCI 3.0 6.2.5.1); with
 * decoding on, the sizes stay 0 and nothing is written.
 */
int bt_pci_probe(const struct bt_cfg_io *io, struct bt_pci_info *r);

#endif
