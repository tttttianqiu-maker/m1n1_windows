/* SPDX-License-Identifier: MIT */
#ifndef HV_DISPLAY_H
#define HV_DISPLAY_H

#include "types.h"

/*
 * `j613 display ...` (P_HV_DISPLAY, proxy opcode 0xc28): the internal panel's DCP, its
 * memory and the GPU, as iBoot left them. docs/J613-GLASS-R3-display.md.
 *
 *   op 1 REPORT(guest_base, guest_end)  ADT only, no MMIO, no state change. Every run.
 *        Logs "display:" and "gpu:" lines: the DCP firmware image and whether m1n1's DCP
 *        iBoot interface knows it, every DCP firmware segment and where it lies (above all
 *        the __OS_LOG buffer the running DCP keeps writing), the boot framebuffer, the
 *        notch, the backlight range, and the GPU's ADT metadata.
 *   op 2 REGS  `j613 display probe`: read-only MMIO, guarded, only with the display power
 *        domain actually on: DCP CPU state, dart-dcp / dart-disp0 lock and streams, and a
 *        walk of the live dart-dcp tables for each firmware segment (what m1n1's own
 *        display_start_dcp() would do to a running DCP).
 *   op 3 PLACEMENT(mode)  `j613 display notch`: 0 the mirror starts at the panel's top
 *        row (default), 1 it is bottom-aligned (a 16:10 guest below the notch rows, which
 *        are cleared once). Read by hv_configure_fb_mirror().
 *
 * Returns a mask of HV_DISPLAY_F_* (op 1, 2), 1/0 (op 3), or 0 for an unknown op.
 */
#define HV_DISPLAY_OP_REPORT    1
#define HV_DISPLAY_OP_REGS      2
#define HV_DISPLAY_OP_PLACEMENT 3

#define HV_DISPLAY_F_DONE             BIT(0)
#define HV_DISPLAY_F_IMAGE_KNOWN      BIT(1)  /* a T8122 DCP image this tree has facts for */
#define HV_DISPLAY_F_IMAGE_EPIC       BIT(2)  /* ... speaking the macOS 12-14 iBoot interface */
#define HV_DISPLAY_F_DCP_RUNNING_ADT  BIT(3)  /* iop-dcp-nub pre-loaded = running = 1 */
#define HV_DISPLAY_F_OSLOG_GUEST      BIT(4)  /* __OS_LOG inside RAM Windows may allocate */
#define HV_DISPLAY_F_OSLOG_M1N1       BIT(5)  /* __OS_LOG inside m1n1's image/heap */
#define HV_DISPLAY_F_SEG_GUEST        BIT(6)  /* another DCP segment inside guest RAM */
#define HV_DISPLAY_F_BOOTFB_GUEST     BIT(7)  /* the scanned-out boot framebuffer too */
#define HV_DISPLAY_F_NOTCH            BIT(8)  /* /product partially-occluded-display */
#define HV_DISPLAY_F_POWER_ON         BIT(16) /* op 2: /arm-io/dcp power domain on */
#define HV_DISPLAY_F_DCP_RUNNING      BIT(17) /* op 2: ASC CPU_CONTROL run bit */
#define HV_DISPLAY_F_DART_DCP_LOCKED  BIT(18)
#define HV_DISPLAY_F_DART_DISP_LOCKED BIT(19)
#define HV_DISPLAY_F_SEG_UNMAPPED     BIT(20) /* a segment dart-dcp does not translate */
#define HV_DISPLAY_F_FAULT            BIT(21) /* a guarded read faulted; reads stopped */

u64 hv_display_call(u64 op, u64 arg1, u64 arg2);

/* 0 top-left (default), 1 bottom-aligned (`j613 display notch`) */
u32 hv_display_mirror_placement(void);

#endif
