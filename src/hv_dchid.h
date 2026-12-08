/* SPDX-License-Identifier: MIT */
#ifndef HV_DCHID_H
#define HV_DCHID_H

#include "types.h"
#include "hv_irq_routes.h"

/*
 * J613 (T8122) built-in keyboard and trackpad.
 *
 * The MTP coprocessor (hv_mtp.c) speaks Apple's DockChannel HID protocol.
 * m1n1 owns it completely: interface discovery, enabling, trackpad firmware
 * upload and power sequencing (AFE reset over SMC GPIO), GPIO requests. HID
 * reports and descriptors reach Windows through a small virtual device
 * ("AVHD", see below) that the J613 transport of drivers/apple-input reads.
 *
 * Guest-visible AVHD device (4 KiB MMIO page at HV_AVHD_IPA, edge vSPI HV_AVHD_GSIV):
 *   0x000 MAGIC     'AVHD' (0x44485641)
 *   0x004 VERSION   2 (1: no KBD_LEDS/FEATURES, no keyboard output report)
 *   0x008 STATUS    bit0 keyboard ready, bit1 trackpad ready, bit2 MTP up,
 *                   bit3 trackpad dimensions valid
 *   0x00c IRQ_ACK   write any value: re-arm the interrupt
 *   0x010 DESC_SEL  write 0 = keyboard, 1 = trackpad descriptor
 *   0x014 DESC_LEN  length of the selected HID report descriptor
 *   0x020 RX_LEN    length of the oldest queued report, 0 if none
 *   0x024 RX_IFACE  0 = keyboard, 1 = trackpad (raw MTP report 0x75)
 *   0x028 RX_POP    write any value: drop the oldest queued report
 *   0x02c RX_DROPS  reports dropped because the queue was full
 *   0x030 IDS       vendor id (15:0), product id (31:16) from the STM
 *   0x034 KBD_LEDS  write: guest keyboard LED output report 1 byte (bit 0 Num
 *                   Lock, 1 Caps Lock, 2 Scroll Lock, 3 Compose, 4 Kana),
 *                   forwarded to the MTP keyboard; read: last value (v2)
 *   0x038 FEATURES  bit0 Caps Lock LED driven, bit1 Fn lock on (v2)
 *   0x040 DIMS      16 bytes: width, height (u32, 1/100 mm), min_x, min_y,
 *                   max_x, max_y (s16) from multi-touch feature report 0xd9
 *   0x100 BATT      battery block, `j613 battery` (dchid_proto.h DCHID_BATT_*)
 *   0x180 LID       lid switch + power button block, `j613 lid` (lid_proto.h
 *                   DCHID_LID_*; ACPI only, VERSION unchanged)
 *   0x200 SENS      SMC sensors block, `j613 sensors` (sensor_proto.h DCHID_SENS_*;
 *                   read-only, polled, VERSION unchanged)
 *   0x400 DESC      1 KiB window: selected descriptor bytes
 *   0x800 REPORT    2 KiB window: oldest queued report bytes
 *
 * Guest report formats (drivers/apple-input/windows/README-J613.md):
 *   keyboard (RX_IFACE 0): input report 1 (10 bytes) and 2 (Consumer
 *     Control, 5 bytes) of dchid_guest_kbd_desc; output report 1 (LEDs) v2+
 *   trackpad (RX_IFACE 1): MTP report 0x75, 38-byte header + n * 30-byte
 *     fingers (Linux hid-magicmouse struct tp_header / tp_finger), n <= 11
 */
#define HV_AVHD_IPA   0x5300000000UL
#define HV_AVHD_SIZE  0x1000UL
#define HV_AVHD_GSIV  HV_IRQ_SYNTHETIC_AVHD_VINTID
#define HV_AVHD_MAGIC 0x44485641
#define HV_AVHD_VERSION  2
#define HV_AVHD_KBD_LEDS 0x034
#define HV_AVHD_FEATURES 0x038
#define HV_AVHD_FEATURE_CAPS_LED (1u << 0)
#define HV_AVHD_FEATURE_FN_LOCK  (1u << 1)

bool hv_dchid_init(void);
void hv_dchid_poll(void);
/* Trackpad firmware ("HIDF" container, asahi tpmtfw-j613.bin) staged by the proxy. */
bool hv_dchid_set_mt_firmware(void *blob, size_t size);
/* Host asked to skip the MTP bring-up (addr 0, size 0). */
bool hv_dchid_mtp_disabled(void);

#endif
