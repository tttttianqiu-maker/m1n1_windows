/* SPDX-License-Identifier: MIT */
#ifndef LID_PROTO_H
#define LID_PROTO_H

#ifdef LID_PROTO_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint32_t u32;
#else
#include "types.h"
#endif

/*
 * J613 lid switch + power button for Windows (`j613 lid on|poll`): the pure part,
 * host-tested in tests/lid_proto_test.c. hv_lid.c does the SMC traffic, logging and IRQ.
 *
 * Source: Linux drivers/input/misc/macsmc-input.c ("input: macsmc-input: New driver to
 * handle the Apple Mac SMC buttons/lid", Hector Martin / Sven Peter, v6 2025-12-15,
 * lore.kernel.org/asahi/20251215-macsmc-subdevs-v6-4-0518cb5f28ae@gmail.com):
 *   - SMC key MSLD (apple_smc_read_u8) = initial lid state, reported as SW_LID: non-zero
 *     means the lid is CLOSED (Linux SW_LID 1 = shut). ACPI _LID is the opposite (non-zero
 *     = open, ACPI 6.5 9.4.1).
 *   - SMC key bHLD (apple_smc_read_u32), bit 0 = power button held (KEY_POWER val & 1).
 *   - SMC notifications (drivers/mfd/macsmc.c: SMC_MSG_NOTIFICATION 0x18, the event in
 *     bits 63:32 of the message; enabled by writing the flag key NTAP = 1 at probe):
 *       type = event >> 16;  0x7201 button, 0x7203 lid
 *       button: code = (event >> 8) & 0xff, pressed = !!(event & 0xff);
 *               0x01 power button, 0x06 Touch ID / power button on MacBooks,
 *               0xfe held briefly (ignored), 0x00 held long: forced power-off follows
 *       lid:    closed = !!((event >> 8) & 0xff)
 */
#define LID_SMC_KEY_MSLD       0x4d534c44u /* 'MSLD' */
#define LID_SMC_KEY_BHLD       0x62484c44u /* 'bHLD' */
#define LID_SMC_KEY_NTAP       0x4e544150u /* 'NTAP' */
#define LID_SMC_EV_BTN         0x7201u
#define LID_SMC_EV_LID         0x7203u
#define LID_SMC_BTN_POWER      0x01u
#define LID_SMC_BTN_TOUCHID    0x06u
#define LID_SMC_BTN_HELD_SHORT 0xfeu
#define LID_SMC_BTN_HELD_LONG  0x00u

/*
 * Guest registers on the AVHD page at DCHID_LID_BASE (after the battery block at 0x100),
 * one u32 each; the DSDT reads them through OperationRegion LIDR (LID0, PWRB, LGED). An
 * m1n1 without the lid, or with `j613 lid off`, reads 0 here: no magic, no devices.
 * AVHD VERSION is not changed: AppleMtpInput never reads this block.
 */
#define DCHID_LID_BASE  0x180
#define DCHID_LID_MAGIC 0x5344494cu /* "LIDS" */
enum {
    DCHID_LID_MAG,  /* +0x00 "LIDS" while the switch is on */
    DCHID_LID_FLG,  /* +0x04 DCHID_LID_F_* */
    DCHID_LID_EVT,  /* +0x08 read-to-clear: DCHID_LID_EVT_* since the last read */
    DCHID_LID_LCNT, /* +0x0c lid changes seen */
    DCHID_LID_PCNT, /* +0x10 power button presses seen */
    DCHID_LID_SRC,  /* +0x14 mode (1 events, 2 poll) | 0x100 SMC notifications arrived */
    DCHID_LID_NREGS
};
#define DCHID_LID_F_LID_PRESENT (1u << 0) /* MSLD readable: LID0 exists */
#define DCHID_LID_F_LID_OPEN    (1u << 1) /* _LID */
#define DCHID_LID_F_BTN_PRESENT (1u << 2) /* bHLD readable: PWRB exists */
#define DCHID_LID_F_BTN_DOWN    (1u << 3) /* diagnostic only */
#define DCHID_LID_EVT_LID       (1u << 0) /* Notify(LID0, 0x80) */
#define DCHID_LID_EVT_BTN       (1u << 1) /* Notify(PWRB, 0x80) */
#define DCHID_LID_SRC_NOTIFIED  0x100u

/* What one input did (for the log). */
enum lid_change {
    LID_CH_NONE,
    LID_CH_CLOSED,
    LID_CH_OPENED,
    LID_CH_PRESSED,
    LID_CH_RELEASED,
    LID_CH_HELD_LONG, /* SMC: power button held, forced power-off follows */
    LID_CH_IGNORED,   /* a notification this file does not use */
};

/*
 * A polled lid reading must repeat this many times in a row before it overrides the
 * state (a single bad SMC read must not close the lid under Windows). Notifications are
 * the SMC's own debounced state and count at once.
 */
#define LID_POLL_CONFIRM 2

struct lid_state {
    u32 regs[DCHID_LID_NREGS];
    u8 poll_closed;  /* last polled MSLD (0/1) */
    u8 poll_repeats; /* how many times in a row */
};

/*
 * Start: mode 1 or 2, the first reads (ok_* false: key unreadable -> that device stays
 * hidden from Windows for this run, as Linux macsmc-input skips a missing key).
 */
void lid_init(struct lid_state *s, u32 mode, bool ok_msld, u8 msld, bool ok_bhld, u32 bhld);
/* A polled MSLD read (only after a good lid_init read). */
enum lid_change lid_poll_lid(struct lid_state *s, u8 msld);
/* A polled bHLD read: a press seen down counts as one press. */
enum lid_change lid_poll_button(struct lid_state *s, u32 bhld);
/* An SMC notification (the 32-bit event). */
enum lid_change lid_notify(struct lid_state *s, u32 event);
/* Guest read of DCHID_LID_EVT: returns and clears the pending events. */
u32 lid_take_events(struct lid_state *s);

#endif
